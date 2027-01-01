// Standalone Windows test of native/power.c. Every call that could change the PC's power state is
// replaced before the source is included, and powrprof.lib isn't linked, so this can't suspend it.
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <powrprof.h>
#include <stdint.h>
#include <stdio.h>

static BOOLEAN allowed = TRUE, suspend_succeeds = TRUE;
static DWORD suspend_error;
static volatile LONG suspends, privileged;
static HANDLE wake;
static ULONGLONG ticks = 5000, unbiased = 50000000;

static BOOLEAN fake_allowed(void) { return allowed; }
static BOOL has_privilege(void) {
    HANDLE token;
    PRIVILEGE_SET set = {.PrivilegeCount = 1, .Control = PRIVILEGE_SET_ALL_NECESSARY};
    BOOL held = FALSE;
    // PrivilegeCheck wants an impersonation token.
    if (!LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &set.Privilege[0].Luid) || !ImpersonateSelf(SecurityIdentification) ||
        !OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) return FALSE;
    PrivilegeCheck(token, &set, &held);
    CloseHandle(token);
    RevertToSelf();
    return held;
}
// Blocks until "resumed", as the real one does.
static BOOLEAN fake_suspend(BOOLEAN hibernate, BOOLEAN force, BOOLEAN no_wake_events) {
    if (hibernate || force || no_wake_events) ExitProcess(99);
    privileged = has_privilege();
    InterlockedIncrement(&suspends);
    WaitForSingleObject(wake, 5000);
    SetLastError(suspend_error);
    return suspend_succeeds;
}
static ULONGLONG fake_ticks(void) { return ticks; }
static BOOL fake_unbiased(ULONGLONG *out) { *out = unbiased; return TRUE; }

#define IsPwrSuspendAllowed fake_allowed
#define SetSuspendState fake_suspend
#define GetTickCount64 fake_ticks
#define QueryUnbiasedInterruptTime fake_unbiased
#include "../native/power.c"

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static MIB_IF_ROW2 port(void) {
    MIB_IF_ROW2 r = {.Type = IF_TYPE_ETHERNET_CSMACD, .PhysicalMediumType = NdisPhysicalMedium802_3,
        .OperStatus = IfOperStatusUp, .MediaConnectState = MediaConnectStateConnected,
        .PhysicalAddressLength = 6, .PhysicalAddress = {2, 17, 34, 51, 68, 85}};
    r.InterfaceAndOperStatusFlags.HardwareInterface = TRUE;
    r.InterfaceAndOperStatusFlags.ConnectorPresent = TRUE;
    return r;
}
#define REFUSED(change) do { MIB_IF_ROW2 r = port(); change; CHECK(!is_wired(&r)); } while (0)

static int adapters(void) {
    MIB_IF_ROW2 good = port();
    CHECK(is_wired(&good));
    REFUSED(r.Type = IF_TYPE_IEEE80211);
    REFUSED(r.Type = IF_TYPE_PROP_VIRTUAL); // Tailscale
    REFUSED(r.Type = IF_TYPE_TUNNEL);
    REFUSED(r.PhysicalMediumType = NdisPhysicalMediumBluetooth);
    REFUSED(r.PhysicalMediumType = NdisPhysicalMediumNative802_11);
    REFUSED(r.PhysicalMediumType = NdisPhysicalMediumUnspecified);
    REFUSED(r.InterfaceAndOperStatusFlags.HardwareInterface = FALSE); // Hyper-V, VPN, VirtualBox
    REFUSED(r.InterfaceAndOperStatusFlags.ConnectorPresent = FALSE);
    REFUSED(r.InterfaceAndOperStatusFlags.FilterInterface = TRUE);
    REFUSED(r.OperStatus = IfOperStatusDown);
    REFUSED(r.MediaConnectState = MediaConnectStateDisconnected);
    REFUSED(r.PhysicalAddressLength = 0);
    REFUSED(r.PhysicalAddressLength = 8);
    REFUSED(r.PhysicalAddress[0] = 3);
    REFUSED(memset(r.PhysicalAddress, 0, 6));
    REFUSED(memset(r.PhysicalAddress, 0xFF, 6));
    CHECK(wired_rank(TRUE, 9000, 50) < wired_rank(FALSE, 1, 1));
    CHECK(wired_rank(TRUE, 25, 50) < wired_rank(TRUE, 35, 1));
    CHECK(wired_rank(TRUE, 25, 4) < wired_rank(TRUE, 25, 5));
    CHECK(wired_rank(FALSE, 0xFFFFFFFF, 0xFFFFFFFF) <= UINT64_MAX);
    uint8_t out[8] = {0};
    CHECK(lm_power_address(out, 5) == -1);
    LARGE_INTEGER a, b, hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&a);
    int n = 0;
    for (int i = 0; i < 20; i++) n = lm_power_address(out, sizeof out);
    QueryPerformanceCounter(&b);
    CHECK(n == -1 || (n == 6 && valid_address(out, 6)));
    printf("This PC: %s wired address, %.2f ms a lookup\n", n == 6 ? "found a" : "no",
           (double)(b.QuadPart - a.QuadPart) * 1000 / (double)hz.QuadPart / 20);
    return 0;
}

static int32_t settled(void) {
    for (int i = 0; i < 500 && lm_power_outcome() == -1; i++) Sleep(10);
    return lm_power_outcome();
}

static int suspending(void) {
    wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    shutdown_privilege(FALSE); // an SSH session starts with it on, a desktop session with it off
    CHECK(!has_privilege());
    CHECK(lm_power_ready() == 0 && suspends == 0 && !has_privilege());
    allowed = FALSE;
    CHECK(lm_power_ready() == -1);
    allowed = TRUE;
    CHECK(lm_power_outcome() == 0);
    // Returns while the suspend call is still blocked, and refuses a second one meanwhile.
    CHECK(lm_power_suspend() == 0);
    for (int i = 0; i < 300 && !suspends; i++) Sleep(10);
    CHECK(suspends == 1 && privileged && lm_power_outcome() == -1);
    CHECK(lm_power_suspend() == -1 && lm_power_outcome() == -1);
    SetEvent(wake);
    CHECK(settled() == 0 && suspends == 1 && !has_privilege());
    suspend_succeeds = FALSE;
    suspend_error = ERROR_NOT_SUPPORTED;
    SetEvent(wake);
    CHECK(lm_power_suspend() == 0 && settled() == ERROR_NOT_SUPPORTED && suspends == 2);
    suspend_error = 0;
    SetEvent(wake);
    CHECK(lm_power_suspend() == 0 && settled() == ERROR_GEN_FAILURE);
    return 0;
}

static int resuming(void) {
    CHECK(!lm_power_resumed());
    ticks += 200; unbiased += 2000000;
    CHECK(!lm_power_resumed());
    ticks += 3600000; unbiased += 36000000000ULL; // an hour awake
    CHECK(!lm_power_resumed());
    ticks += 4200; unbiased += 2000000; // four seconds asleep
    CHECK(lm_power_resumed());
    CHECK(!lm_power_resumed());
    return 0;
}

int main(void) {
    if (adapters() || suspending() || resuming()) return 1;
    printf("PASS: adapter choice, dry-run suspend, resume detection\n");
    return 0;
}
