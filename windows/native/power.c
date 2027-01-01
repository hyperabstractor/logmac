// Suspending this PC, and the hardware address another device needs to wake it.
// Nothing here changes a power plan, a firewall rule or an adapter setting.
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
#include <stdlib.h>
#include <string.h>

// ---- Suspend ----

// Desktop users hold this privilege, but it is off until asked for. Returns a Win32 error.
static DWORD shutdown_privilege(BOOL on) {
    HANDLE token;
    TOKEN_PRIVILEGES p = {.PrivilegeCount = 1};
    p.Privileges[0].Attributes = on ? SE_PRIVILEGE_ENABLED : 0;
    if (!LookupPrivilegeValueW(NULL, SE_SHUTDOWN_NAME, &p.Privileges[0].Luid) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return GetLastError();
    AdjustTokenPrivileges(token, FALSE, &p, 0, NULL, NULL);
    DWORD error = GetLastError(); // ERROR_NOT_ALL_ASSIGNED also counts as success there
    CloseHandle(token);
    return error;
}

// 0 when this PC has a sleep state (S1 to S3) and this user may enter it.
int32_t lm_power_ready(void) {
    if (!IsPwrSuspendAllowed()) return -1;
    DWORD error = shutdown_privilege(TRUE);
    shutdown_privilege(FALSE);
    return error ? -1 : 0;
}

static volatile LONG suspend_outcome; // -1 while suspending, 0 after a resume, or a Win32 error

static DWORD WINAPI suspend_main(void *unused) {
    (void)unused;
    DWORD error = shutdown_privilege(TRUE);
    // Sleep, not hibernate; no force; leave wake events on. Returns only after the PC has resumed.
    if (!error && !SetSuspendState(FALSE, FALSE, FALSE)) {
        error = GetLastError();
        if (!error) error = ERROR_GEN_FAILURE;
    }
    shutdown_privilege(FALSE);
    InterlockedExchange(&suspend_outcome, (LONG)error);
    return 0;
}

// Starts suspending on its own thread, so the socket loop never waits for it. 0 when started.
int32_t lm_power_suspend(void) {
    if (InterlockedExchange(&suspend_outcome, -1) == -1) return -1;
    HANDLE thread = CreateThread(NULL, 0, suspend_main, NULL, 0, NULL);
    if (!thread) {
        InterlockedExchange(&suspend_outcome, 0);
        return -1;
    }
    CloseHandle(thread);
    return 0;
}

int32_t lm_power_outcome(void) { return InterlockedCompareExchange(&suspend_outcome, 0, 0); }

// 1 on the first call after any suspend, whoever asked for it. GetTickCount64 counts the time
// spent suspended and the unbiased clock doesn't, so the gap between them only grows then.
int32_t lm_power_resumed(void) {
    static int64_t last;
    static BOOL seen;
    ULONGLONG awake;
    if (!QueryUnbiasedInterruptTime(&awake)) return 0;
    int64_t asleep = (int64_t)GetTickCount64() - (int64_t)(awake / 10000);
    BOOL resumed = seen && asleep - last > 1000;
    last = asleep;
    seen = TRUE;
    return resumed;
}

// ---- Wake address ----

// A magic packet has to name one network card: six bytes, not all zero, not a group address.
static BOOL valid_address(const uint8_t *mac, size_t n) {
    static const uint8_t zero[6];
    return n == 6 && !(mac[0] & 1) && memcmp(mac, zero, 6) != 0;
}

// A connected, physical Ethernet port. The driver's own flags rule out Tailscale, Hyper-V, VPN and
// other virtual adapters, whatever they are called; the physical medium rules out Wi-Fi and Bluetooth.
static BOOL is_wired(const MIB_IF_ROW2 *r) {
    return r->Type == IF_TYPE_ETHERNET_CSMACD && r->PhysicalMediumType == NdisPhysicalMedium802_3 &&
        r->InterfaceAndOperStatusFlags.HardwareInterface && r->InterfaceAndOperStatusFlags.ConnectorPresent &&
        !r->InterfaceAndOperStatusFlags.FilterInterface && r->OperStatus == IfOperStatusUp &&
        r->MediaConnectState == MediaConnectStateConnected &&
        valid_address(r->PhysicalAddress, r->PhysicalAddressLength);
}

// Lowest wins: a port with a gateway, then Windows' own preference, then a stable order.
static uint64_t wired_rank(BOOL gateway, ULONG metric, NET_IFINDEX index) {
    return (gateway ? 0 : 1ULL << 63) | (uint64_t)(metric & 0x7FFFFFFF) << 32 | index;
}

// The active wired port's hardware address. Returns 6, or -1 when there is none.
int32_t lm_power_address(uint8_t *out, size_t out_n) {
    // Hyper-V's external switch takes the IP address off the physical port, so list unbound ones too.
    const ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_INCLUDE_ALL_INTERFACES | GAA_FLAG_SKIP_UNICAST |
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
    if (out_n < 6) return -1;
    ULONG size = 32 * 1024, error = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES *all = NULL;
    for (int tries = 0; error == ERROR_BUFFER_OVERFLOW && tries < 3; tries++) {
        free(all);
        all = malloc(size);
        if (!all) return -1;
        error = GetAdaptersAddresses(AF_UNSPEC, flags, NULL, all, &size);
    }
    int32_t rc = -1;
    uint64_t best = UINT64_MAX;
    for (IP_ADAPTER_ADDRESSES *a = error ? NULL : all; a; a = a->Next) {
        MIB_IF_ROW2 row = {.InterfaceLuid = a->Luid};
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD || GetIfEntry2(&row) != NO_ERROR || !is_wired(&row)) continue;
        uint64_t rank = wired_rank(a->FirstGatewayAddress != NULL, a->Ipv4Metric, row.InterfaceIndex);
        if (rank >= best) continue;
        best = rank;
        memcpy(out, row.PhysicalAddress, 6);
        rc = 6;
    }
    free(all);
    return rc;
}
