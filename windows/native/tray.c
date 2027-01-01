// The poll loop owns every socket and all session state. The UI thread only
// exchanges display snapshots and revision-checked menu actions with it.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

typedef struct {
    WCHAR name[96], chip[128], address[96];
    double cpu;
    uint64_t mem_used, mem_total, disk_used, disk_total;
    int online, paired, pairing;
} TrayView;

#include "tray_paint.h"

#define CLASS_NAME L"LogMac.Companion.Tray.1"
#define ICON_ID 1
#define TRAY_EVENT (WM_APP + 1)
#define REFRESH (WM_APP + 2)
#define OPEN_PANEL (WM_APP + 3)
#define TRAY_EXIT (WM_APP + 4)
#define SAVE_ERROR (WM_APP + 5)
#define SLEEP_ERROR (WM_APP + 6)
#define MAX_DEVICES 256
#define ID_PANEL 1
#define ID_PAIR 2
#define ID_EXIT 3
#define ID_ALLOW 1000
#define ID_REMOVE 2000
#define ID_POWER 3000

enum { DEVICE_ONLINE = 1, DEVICE_CAN_QUIT = 2, DEVICE_CAN_POWER = 4 };
typedef struct { WCHAR name[128]; unsigned state; } Device;
typedef struct {
    TrayView panel;
    Device devices[MAX_DEVICES];
    uint64_t revision;
    WCHAR peer[128], code[16];
} Snapshot;

// 'building' belongs to Blood, 'shown' to the UI. Only the handoff and single
// outstanding command require locking; no lock is held across a Windows call.
static Snapshot building, handoff, shown;
static SRWLOCK lock = SRWLOCK_INIT;
static char command[64];
static uint64_t command_revision;
static HANDLE ui_thread, ready;
static HWND panel;
static NOTIFYICONDATAW icon;
static UINT taskbar_created;
static int hover, focus, pressed, in_menu, prompting;
static int dpi = 96;
static uint64_t prompted;
static LONG quitting;

static void text_from_utf8(WCHAR *dest, int capacity, const uint8_t *src, size_t length) {
    int n = length && length <= INT_MAX
        ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)src, (int)length, dest, capacity - 1)
        : 0;
    dest[n] = 0;
}

static void send_action(uint64_t revision, const char *verb, int number) {
    AcquireSRWLockExclusive(&lock);
    if (!command[0] && revision == handoff.revision) {
        command_revision = revision;
        if (number) sprintf_s(command, sizeof command, "%s %d", verb, number);
        else strcpy_s(command, sizeof command, verb);
    }
    ReleaseSRWLockExclusive(&lock);
}

int32_t lm_tray_command(uint64_t revision, uint8_t *out, size_t capacity) {
    if (InterlockedCompareExchange(&quitting, 0, 0) && capacity) {
        out[0] = 'q';
        return 1;
    }
    int32_t n = -1;
    AcquireSRWLockExclusive(&lock);
    if (command[0] && command_revision == revision && strlen(command) <= capacity) {
        n = (int32_t)strlen(command);
        memcpy(out, command, n);
    }
    command[0] = 0;
    ReleaseSRWLockExclusive(&lock);
    return n;
}

void lm_tray_begin(double cpu, uint64_t used, uint64_t total, int64_t disk, int64_t size) {
    TrayView *v = &building.panel;
    v->cpu = cpu;
    v->mem_used = used;
    v->mem_total = total;
    v->disk_used = disk;
    v->disk_total = size;
    v->paired = v->online = 0;
}

void lm_tray_device(const uint8_t *name, size_t len, uint32_t state) {
    TrayView *v = &building.panel;
    if (state & DEVICE_ONLINE) v->online++;
    int i = v->paired++;
    if (i >= MAX_DEVICES) return;
    Device *d = &building.devices[i];
    text_from_utf8(d->name, ARRAYSIZE(d->name), name, len);
    if (!d->name[0]) wcscpy_s(d->name, ARRAYSIZE(d->name), L"Device");
    d->state = state;
}

void lm_tray_publish(uint64_t revision, uint32_t pairing,
                     const uint8_t *peer, size_t plen, const uint8_t *code, size_t clen) {
    building.revision = revision;
    building.panel.pairing = (int)pairing;
    text_from_utf8(building.peer, ARRAYSIZE(building.peer), peer, plen);
    text_from_utf8(building.code, ARRAYSIZE(building.code), code, clen);
    AcquireSRWLockExclusive(&lock);
    handoff = building;
    ReleaseSRWLockExclusive(&lock);
    PostMessageW(panel, REFRESH, 0, 0);
}

static int pixels(int dips) { return MulDiv(dips, dpi, 96); }
static int hit_test(POINT p) {
    if (p.y < pixels(TP_BTN_Y) || p.y >= pixels(TP_BTN_Y + TP_BTN_H)) return 0;
    if (p.x >= pixels(TP_DEV_X) && p.x < pixels(TP_DEV_X + TP_DEV_W)) return 1;
    if (p.x >= pixels(TP_PAIR_X) && p.x < pixels(TP_PAIR_X + TP_PAIR_W)) return 2;
    return 0;
}

static void add_icon(void) {
    if (!Shell_NotifyIconW(NIM_ADD, &icon)) {
        SetTimer(panel, 1, 2500, NULL);
        return;
    }
    KillTimer(panel, 1);
    icon.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &icon);
}

static POINT anchor(void) {
    NOTIFYICONIDENTIFIER id = { .cbSize = sizeof id, .hWnd = panel, .uID = ICON_ID };
    RECT r;
    POINT pt;
    if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &r))) {
        pt.x = (r.left + r.right) / 2;
        pt.y = (r.top + r.bottom) / 2;
    } else GetCursorPos(&pt);
    return pt;
}

static void show_panel(void) {
    POINT pt = anchor();
    MONITORINFO mi = { .cbSize = sizeof mi };
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    RECT w = mi.rcWork;
    // Position on the target monitor before asking for per-monitor DPI.
    if (!IsWindowVisible(panel))
        SetWindowPos(panel, NULL, pt.x, pt.y, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
    dpi = (int)GetDpiForWindow(panel);
    int width = pixels(TP_W), height = pixels(TP_H), margin = pixels(9);
    int x = pt.x - width / 2;
    int y = pt.y > (w.top + w.bottom) / 2 ? pt.y - height - pixels(20) : pt.y + pixels(20);
    x = max(w.left + margin, min(x, w.right - width - margin));
    y = max(w.top + margin, min(y, w.bottom - height - margin));
    hover = pressed = focus = 0;
    SetWindowPos(panel, HWND_TOPMOST, x, y, width, height, SWP_SHOWWINDOW);
    SetForegroundWindow(panel);
    SetFocus(panel);
    InvalidateRect(panel, NULL, FALSE);
}

static void pair_action(void) {
    send_action(shown.revision, shown.panel.pairing ? "stop" : "p", 0);
}

// Do not allow a stale menu selection to address a different viewer. Win32
// runs a nested message loop while menus and confirmations are displayed.
static void open_menu(POINT pt, BOOL root) {
    if (in_menu || prompting) return;
    in_menu = 1;
    uint64_t revision = shown.revision;
    HMENU menu = CreatePopupMenu();
    if (root) {
        AppendMenuW(menu, MF_STRING, ID_PANEL, L"Show &stats");
        AppendMenuW(menu, MF_STRING, ID_PAIR, shown.panel.pairing ? L"Stop &pairing" : L"&Pair device");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    int count = min(shown.panel.paired, MAX_DEVICES);
    if (!count) AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"No paired devices");
    for (int i = 0; i < count; ++i) {
        Device d = shown.devices[i];
        for (WCHAR *s = d.name; *s; ++s) if (*s == '&') *s = 0xFF06;
        WCHAR label[192];
        swprintf_s(label, ARRAYSIZE(label), L"%d. %ls   \x00b7   %ls", i + 1, d.name,
                   (d.state & DEVICE_ONLINE) ? L"Connected" : L"Offline");
        HMENU sub = CreatePopupMenu();
        AppendMenuW(sub, MF_STRING | (d.state & DEVICE_CAN_QUIT ? MF_CHECKED : 0),
                    ID_ALLOW + i, L"Can quit apps");
        AppendMenuW(sub, MF_STRING | (d.state & DEVICE_CAN_POWER ? MF_CHECKED : 0),
                    ID_POWER + i, L"Can control power");
        AppendMenuW(sub, MF_STRING, ID_REMOVE + i, L"Remove pairing\x2026");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, label);
    }
    if (root) {
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, MF_STRING, ID_EXIT, L"&Quit LogMac");
    }
    SetForegroundWindow(panel);
    int action = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                   pt.x, pt.y, panel, NULL);
    DestroyMenu(menu);
    if (action == ID_EXIT) InterlockedExchange(&quitting, 1);
    else if (action == ID_PANEL) show_panel();
    else if (revision == shown.revision) {
        if (action == ID_PAIR) pair_action();
        else if (action >= ID_ALLOW && action < ID_ALLOW + count) {
            int i = action - ID_ALLOW;
            send_action(revision, shown.devices[i].state & DEVICE_CAN_QUIT ? "deny" : "allow", i + 1);
        } else if (action >= ID_POWER && action < ID_POWER + count) {
            int i = action - ID_POWER;
            send_action(revision, shown.devices[i].state & DEVICE_CAN_POWER ? "deny-power" : "allow-power", i + 1);
        } else if (action >= ID_REMOVE && action < ID_REMOVE + count) {
            int i = action - ID_REMOVE;
            WCHAR question[256];
            swprintf_s(question, ARRAYSIZE(question), L"Remove %ls? You will need to pair it again.", shown.devices[i].name);
            if (MessageBoxW(panel, question, L"LogMac", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) == IDYES)
                send_action(revision, "r", i + 1);
        }
    }
    in_menu = 0;
    PostMessageW(panel, REFRESH, 0, 0);
    PostMessageW(panel, WM_NULL, 0, 0);
}

static void refresh(void) {
    AcquireSRWLockShared(&lock);
    shown = handoff;
    ReleaseSRWLockShared(&lock);
    InvalidateRect(panel, NULL, FALSE);
    if (prompting && shown.panel.pairing != 2) {
        HWND dialog = GetLastActivePopup(panel);
        if (dialog && dialog != panel && GetWindow(dialog, GW_OWNER) == panel)
            PostMessageW(dialog, WM_CLOSE, 0, 0);
    }
    if (in_menu || prompting || shown.panel.pairing != 2 || prompted == shown.revision) return;
    uint64_t revision = prompted = shown.revision;
    WCHAR question[384];
    swprintf_s(question, ARRAYSIZE(question),
               L"%ls wants to pair with %ls.\n\n        %ls\n\nDo both screens show this code?",
               shown.peer, shown.panel.name, shown.code);
    prompting = 1;
    int result = MessageBoxW(panel, question, L"LogMac pairing",
                             MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST);
    prompting = 0;
    if (revision == shown.revision) send_action(revision, result == IDYES ? "y" : "n", 0);
    else PostMessageW(panel, REFRESH, 0, 0);
}

static void activate(int button) {
    if (button == 2) pair_action();
    if (button == 1) {
        POINT pt = { pixels(TP_DEV_X), pixels(TP_BTN_Y + TP_BTN_H) };
        ClientToScreen(panel, &pt);
        open_menu(pt, FALSE);
    }
}

static LRESULT CALLBACK tray_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == taskbar_created && taskbar_created) { add_icon(); return 0; }
    switch (msg) {
    case WM_TIMER: if (wp == 1) add_icon(); return 0;
    case SAVE_ERROR:
        MessageBoxW(hwnd, L"Could not save the device settings. The previous permissions are still in effect.",
                    L"LogMac", MB_OK | MB_ICONERROR);
        return 0;
    case SLEEP_ERROR:
        // A notification rather than a dialog: whoever asked is probably not at this PC.
        icon.uFlags |= NIF_INFO;
        icon.dwInfoFlags = NIIF_WARNING;
        wcscpy_s(icon.szInfoTitle, ARRAYSIZE(icon.szInfoTitle), L"This PC didn\x2019t go to sleep");
        wcscpy_s(icon.szInfo, ARRAYSIZE(icon.szInfo), L"A paired device asked for sleep, but Windows refused.");
        Shell_NotifyIconW(NIM_MODIFY, &icon);
        icon.uFlags &= ~NIF_INFO;
        return 0;
    case REFRESH: refresh(); return 0;
    case OPEN_PANEL: show_panel(); return 0;
    case TRAY_EVENT:
        switch (LOWORD(lp)) {
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
            else show_panel();
            break;
        case WM_CONTEXTMENU: open_menu(anchor(), TRUE); break;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !in_menu && !prompting) ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_MOUSEMOVE: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = hit_test(p);
        if (hit != hover) {
            hover = hit;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        hover = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        pressed = hit_test(p);
        SetCapture(hwnd);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        int hit = pressed;
        pressed = 0;
        ReleaseCapture();
        if (hit && hit == hit_test(p)) activate(hit);
        return 0;
    }
    case WM_CAPTURECHANGED: pressed = 0; return 0;
    case WM_CONTEXTMENU: {
        POINT pt;
        GetCursorPos(&pt);
        open_menu(pt, TRUE);
        return 0;
    }
    case WM_KEYDOWN:
        switch (wp) {
        case VK_ESCAPE: ShowWindow(hwnd, SW_HIDE); break;
        case VK_TAB: case VK_LEFT: case VK_RIGHT:
            focus = focus == 1 ? 2 : 1;
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case VK_SPACE: case VK_RETURN:
            if (!(lp & (1L << 30))) activate(focus);
            break;
        }
        return 0;
    case WM_DPICHANGED: {
        dpi = HIWORD(wp);
        const RECT *next = (const RECT *)lp;
        if (IsWindowVisible(hwnd))
            SetWindowPos(hwnd, NULL, next->left, next->top, pixels(TP_W), pixels(TP_H),
                         SWP_NOACTIVATE | SWP_NOZORDER);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        int w = pixels(TP_W), h = pixels(TP_H);
        HDC back = CreateCompatibleDC(dc);
        HBITMAP image = CreateCompatibleBitmap(dc, w, h);
        HGDIOBJ old = SelectObject(back, image);
        tray_paint(back, dpi, &shown.panel, hover, focus);
        BitBlt(dc, 0, 0, w, h, back, 0, 0, SRCCOPY);
        SelectObject(back, old);
        DeleteObject(image);
        DeleteDC(back);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case TRAY_EXIT: DestroyWindow(hwnd); return 0;
    case WM_CLOSE: ShowWindow(hwnd, SW_HIDE); return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &icon);
        if (icon.hIcon) DestroyIcon(icon.hIcon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI tray_main(void *unused) {
    (void)unused;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc = { .lpfnWndProc = tray_proc, .hInstance = GetModuleHandleW(NULL),
                     .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = CLASS_NAME,
                     .style = CS_DROPSHADOW };
    if (RegisterClassW(&wc))
        panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, CLASS_NAME, L"LogMac",
                                WS_POPUP, 0, 0, 1, 1, NULL, NULL, wc.hInstance, NULL);
    if (!panel) { SetEvent(ready); return 1; }
    int round = 2;
    DwmSetWindowAttribute(panel, 33, &round, sizeof round);
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    icon.cbSize = sizeof icon;
    icon.hWnd = panel;
    icon.uID = ICON_ID;
    icon.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    icon.uCallbackMessage = TRAY_EVENT;
    icon.hIcon = tray_icon(GetSystemMetrics(SM_CXSMICON));
    wcscpy_s(icon.szTip, ARRAYSIZE(icon.szTip), L"LogMac  \x00b7  Click for stats, right-click for options");
    if (!icon.hIcon) {
        DestroyWindow(panel);
        panel = NULL;
        SetEvent(ready);
        return 1;
    }
    add_icon();
    SetEvent(ready);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    InterlockedExchange(&quitting, 1);
    return 0;
}

int32_t lm_tray_activate(void) {
    HWND other = FindWindowW(CLASS_NAME, NULL);
    if (!other) return 0;
    PostMessageW(other, OPEN_PANEL, 0, 0);
    return 1;
}

int32_t lm_tray_start(const uint8_t *name, size_t n, const uint8_t *chip, size_t c,
                      const uint8_t *address, size_t a) {
    text_from_utf8(building.panel.name, ARRAYSIZE(building.panel.name), name, n);
    text_from_utf8(building.panel.chip, ARRAYSIZE(building.panel.chip), chip, c);
    text_from_utf8(building.panel.address, ARRAYSIZE(building.panel.address), address, a);
    building.panel.cpu = -1;
    handoff = shown = building;
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ready) return -1;
    ui_thread = CreateThread(NULL, 0, tray_main, NULL, 0, NULL);
    if (ui_thread) WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    return panel ? 0 : -1;
}

void lm_tray_stop(void) {
    if (!ui_thread) return;
    PostMessageW(panel, TRAY_EXIT, 0, 0);
    WaitForSingleObject(ui_thread, 2000);
    CloseHandle(ui_thread);
}

void lm_tray_save_error(void) {
    if (panel) PostMessageW(panel, SAVE_ERROR, 0, 0);
}

void lm_tray_sleep_error(void) {
    if (panel) PostMessageW(panel, SLEEP_ERROR, 0, 0);
}

void lm_tray_error(const uint8_t *message, size_t len) {
    WCHAR text[512];
    text_from_utf8(text, ARRAYSIZE(text), message, len);
    MessageBoxW(NULL, text, L"LogMac", MB_ICONERROR | MB_OK);
}
