// Only request a normal close for a visible app in this user's session.
// Keep the process handle open while checking its identity and selecting its window.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>

typedef struct { DWORD pid; HWND window; } WindowSearch;

static BOOL CALLBACK find_window(HWND window, LPARAM context) {
    WindowSearch *search = (WindowSearch *)context;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != search->pid || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) ||
        !IsWindowEnabled(window) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
    search->window = window;
    return FALSE;
}

static BOOL same_user(HANDLE process) {
    HANDLE mine = NULL, theirs = NULL;
    union { TOKEN_USER user; BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } a, b;
    DWORD n;
    BOOL match = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mine) &&
        OpenProcessToken(process, TOKEN_QUERY, &theirs) &&
        GetTokenInformation(mine, TokenUser, &a, sizeof a, &n) &&
        GetTokenInformation(theirs, TokenUser, &b, sizeof b, &n) &&
        EqualSid(a.user.User.Sid, b.user.User.Sid);
    if (mine) CloseHandle(mine);
    if (theirs) CloseHandle(theirs);
    return match;
}

// 0 accepted, 1 gone, 2 protected/no app window, 3 failed.
int32_t lm_close_app(uint32_t pid, uint64_t started) {
    DWORD mine, other, shell = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    if (pid <= 4 || pid == GetCurrentProcessId() || pid == shell || !started ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &mine) ||
        !ProcessIdToSessionId(pid, &other) || !mine || other != mine) return 2;
    HANDLE app = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!app) return GetLastError() == ERROR_INVALID_PARAMETER ? 1 : 2;
    FILETIME born, exited, kernel, user;
    int32_t result = 2;
    if (same_user(app) && GetProcessTimes(app, &born, &exited, &kernel, &user)) {
        if ((((uint64_t)born.dwHighDateTime << 32) | born.dwLowDateTime) != started) {
            result = 1;
        } else {
            WindowSearch search = {pid, NULL};
            EnumWindows(find_window, (LPARAM)&search);
            DWORD owner = 0;
            if (search.window && GetWindowThreadProcessId(search.window, &owner) && owner == pid &&
                WaitForSingleObject(app, 0) == WAIT_TIMEOUT) {
                result = PostMessageW(search.window, WM_CLOSE, 0, 0) ? 0 : 3;
            }
        }
    }
    CloseHandle(app);
    return result;
}
