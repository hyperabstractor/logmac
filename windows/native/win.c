// Windows side of the LogMac companion: CNG crypto, DPAPI, system counters and console input.
// No cryptographic algorithm is implemented here; everything goes through bcrypt.dll / crypt32.dll.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#define PSAPI_VERSION 2
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>

#define OK(s) ((s) >= 0)
#define KEY_LEN 32

// ---- Crypto (CNG) ----

int32_t lm_random(uint8_t *out, size_t n) {
    return OK(BCryptGenRandom(NULL, out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) ? 0 : -1;
}

int32_t lm_sha256(const uint8_t *in, size_t n, uint8_t *out, size_t out_n) {
    if (out_n != 32) return -1;
    return OK(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)in, (ULONG)n, out, 32)) ? 0 : -1;
}

int32_t lm_hmac_sha256(const uint8_t *key, size_t key_n, const uint8_t *in, size_t n, uint8_t *out, size_t out_n) {
    if (out_n != 32) return -1;
    return OK(BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, (PUCHAR)key, (ULONG)key_n, (PUCHAR)in, (ULONG)n, out, 32)) ? 0 : -1;
}

static BCRYPT_ALG_HANDLE open_x25519(void) {
    BCRYPT_ALG_HANDLE alg = NULL;
    if (!OK(BCryptOpenAlgorithmProvider(&alg, BCRYPT_ECDH_ALGORITHM, NULL, 0))) return NULL;
    if (!OK(BCryptSetProperty(alg, BCRYPT_ECC_CURVE_NAME, (PUCHAR)BCRYPT_ECC_CURVE_25519,
                              sizeof(BCRYPT_ECC_CURVE_25519), 0))) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return NULL;
    }
    return alg;
}

// CNG blob: header, X (32), Y (32, zero), then d (32) for private keys.
typedef struct {
    BCRYPT_ECCKEY_BLOB head;
    uint8_t x[KEY_LEN], y[KEY_LEN], d[KEY_LEN];
} EccBlob;

// `priv` gets CNG's own private blob; it only ever goes back into lm_x25519_hkdf.
int32_t lm_x25519_generate(uint8_t *priv, size_t priv_n, uint8_t *pub, size_t pub_n) {
    if (priv_n != sizeof(EccBlob) || pub_n != KEY_LEN) return -1;
    int32_t rc = -1;
    BCRYPT_KEY_HANDLE key = NULL;
    BCRYPT_ALG_HANDLE alg = open_x25519();
    if (!alg) return -2;
    EccBlob blob = {0};
    ULONG got = 0;
    if (OK(BCryptGenerateKeyPair(alg, &key, 255, 0)) && OK(BCryptFinalizeKeyPair(key, 0)) &&
        OK(BCryptExportKey(key, NULL, BCRYPT_ECCPRIVATE_BLOB, (PUCHAR)&blob, sizeof blob, &got, 0)) &&
        got == sizeof blob) {
        memcpy(priv, &blob, sizeof blob);
        memcpy(pub, blob.x, KEY_LEN);
        rc = 0;
    }
    SecureZeroMemory(&blob, sizeof blob);
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);
    return rc;
}

static int32_t hkdf(const uint8_t *secret, const uint8_t *salt, size_t salt_n,
                    const uint8_t *info, size_t info_n, uint8_t *out) {
    int32_t rc = -1;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE key = NULL;
    ULONG got = 0;
    if (OK(BCryptOpenAlgorithmProvider(&alg, BCRYPT_HKDF_ALGORITHM, NULL, 0)) &&
        OK(BCryptGenerateSymmetricKey(alg, &key, NULL, 0, (PUCHAR)secret, KEY_LEN, 0)) &&
        OK(BCryptSetProperty(key, BCRYPT_HKDF_HASH_ALGORITHM, (PUCHAR)BCRYPT_SHA256_ALGORITHM,
                             sizeof(BCRYPT_SHA256_ALGORITHM), 0)) &&
        OK(BCryptSetProperty(key, BCRYPT_HKDF_SALT_AND_FINALIZE, (PUCHAR)salt, (ULONG)salt_n, 0))) {
        BCryptBuffer buffer = {(ULONG)info_n, KDF_HKDF_INFO, (PVOID)info};
        BCryptBufferDesc desc = {BCRYPTBUFFER_VERSION, 1, &buffer};
        if (OK(BCryptKeyDerivation(key, &desc, out, 32, &got, 0)) && got == 32) rc = 0;
    }
    if (key) BCryptDestroyKey(key);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return rc;
}

int32_t lm_x25519_hkdf(const uint8_t *priv, size_t priv_n, const uint8_t *peer, size_t peer_n,
                       const uint8_t *salt, size_t salt_n, const uint8_t *info, size_t info_n,
                       uint8_t *out, size_t out_n) {
    if (priv_n != sizeof(EccBlob) || peer_n != KEY_LEN || out_n != 32) return -1;
    int32_t rc = -1;
    uint8_t secret[KEY_LEN] = {0};
    BCRYPT_KEY_HANDLE mine = NULL, theirs = NULL;
    BCRYPT_SECRET_HANDLE agreed = NULL;
    BCRYPT_ALG_HANDLE alg = open_x25519();
    if (!alg) return -2;
    struct { BCRYPT_ECCKEY_BLOB head; uint8_t x[KEY_LEN], y[KEY_LEN]; } peer_blob = {0};
    peer_blob.head.dwMagic = BCRYPT_ECDH_PUBLIC_GENERIC_MAGIC;
    peer_blob.head.cbKey = KEY_LEN;
    memcpy(peer_blob.x, peer, KEY_LEN);
    peer_blob.x[KEY_LEN - 1] &= 0x7F; // RFC 7748: ignore the top bit
    ULONG got = 0;
    if (OK(BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPRIVATE_BLOB, &mine, (PUCHAR)priv, (ULONG)priv_n, 0)) &&
        OK(BCryptImportKeyPair(alg, NULL, BCRYPT_ECCPUBLIC_BLOB, &theirs, (PUCHAR)&peer_blob, sizeof peer_blob,
                               BCRYPT_NO_KEY_VALIDATION)) &&
        OK(BCryptSecretAgreement(mine, theirs, &agreed, 0)) &&
        OK(BCryptDeriveKey(agreed, BCRYPT_KDF_RAW_SECRET, NULL, secret, sizeof secret, &got, 0)) && got == KEY_LEN) {
        // CNG hands the raw secret back big-endian; RFC 7748 and CryptoKit use little-endian.
        uint8_t any = 0;
        for (int i = 0; i < KEY_LEN / 2; i++) {
            uint8_t t = secret[i];
            secret[i] = secret[KEY_LEN - 1 - i];
            secret[KEY_LEN - 1 - i] = t;
        }
        for (int i = 0; i < KEY_LEN; i++) any |= secret[i];
        // An all-zero secret means a low-order peer key.
        if (any) rc = hkdf(secret, salt, salt_n, info, info_n, out);
    }
    SecureZeroMemory(secret, sizeof secret);
    if (agreed) BCryptDestroySecret(agreed);
    if (theirs) BCryptDestroyKey(theirs);
    if (mine) BCryptDestroyKey(mine);
    BCryptCloseAlgorithmProvider(alg, 0);
    return rc;
}

// DPAPI, bound to this Windows user. Both return the output length, or -1.
static int32_t dpapi(int seal, const uint8_t *in, size_t n, uint8_t *out, size_t out_n) {
    DATA_BLOB src = {(DWORD)n, (BYTE *)in}, dst = {0};
    BOOL ok = seal ? CryptProtectData(&src, L"LogMac pairing", NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &dst)
                   : CryptUnprotectData(&src, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &dst);
    if (!ok) return -1;
    int32_t rc = -1;
    if (dst.cbData <= out_n) {
        memcpy(out, dst.pbData, dst.cbData);
        rc = (int32_t)dst.cbData;
    }
    SecureZeroMemory(dst.pbData, dst.cbData);
    LocalFree(dst.pbData);
    return rc;
}
int32_t lm_protect(const uint8_t *in, size_t n, uint8_t *out, size_t out_n) { return dpapi(1, in, n, out, out_n); }
int32_t lm_unprotect(const uint8_t *in, size_t n, uint8_t *out, size_t out_n) { return dpapi(0, in, n, out, out_n); }

// Creates `path` (UTF-8) readable only by this user, SYSTEM and Administrators; files made in it inherit
// that. An existing folder keeps its permissions. Returns 0 when the folder is there afterwards.
int32_t lm_private_dir(const uint8_t *path, size_t n) {
    wchar_t wide[1024], sddl[512];
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)path, (int)n, wide, 1023);
    if (chars <= 0) return -1;
    wide[chars] = 0;

    int32_t rc = -1;
    HANDLE token = NULL;
    LPWSTR sid = NULL;
    PSECURITY_DESCRIPTOR sd = NULL;
    union { TOKEN_USER user; uint8_t room[256]; } info;
    DWORD got;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
        GetTokenInformation(token, TokenUser, &info, sizeof info, &got) &&
        ConvertSidToStringSidW(info.user.User.Sid, &sid) &&
        swprintf_s(sddl, 512, L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;%s)", sid) > 0 &&
        ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) {
        SECURITY_ATTRIBUTES sa = {sizeof sa, sd, FALSE};
        if (CreateDirectoryW(wide, &sa) || GetLastError() == ERROR_ALREADY_EXISTS) rc = 0;
    }
    if (sd) LocalFree(sd);
    if (sid) LocalFree(sid);
    if (token) CloseHandle(token);
    return rc;
}

// ---- System stats ----

typedef struct {
    double cpu; // 0-100, or -1 before the second sample
    uint64_t mem_used, mem_total;
    int64_t disk_used, disk_total;
} LmStats;

static uint64_t ft(FILETIME t) { return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime; }

int32_t lm_stats(LmStats *s) {
    static uint64_t last_idle, last_total;
    static double last_cpu = -1;
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return -1;
    uint64_t i = ft(idle), total = ft(kernel) + ft(user); // kernel time includes idle time
    if (last_total && total > last_total) {
        double busy = 1.0 - (double)(i - last_idle) / (double)(total - last_total);
        last_cpu = busy < 0 ? 0 : busy > 1 ? 100 : busy * 100;
    }
    last_idle = i;
    last_total = total;
    s->cpu = last_cpu;

    MEMORYSTATUSEX mem = {.dwLength = sizeof mem};
    if (!GlobalMemoryStatusEx(&mem)) return -1;
    s->mem_total = mem.ullTotalPhys;
    s->mem_used = mem.ullTotalPhys - mem.ullAvailPhys;

    wchar_t windows[MAX_PATH] = L"C:\\";
    GetWindowsDirectoryW(windows, MAX_PATH);
    windows[3] = 0; // "C:\"
    ULARGE_INTEGER avail, size, unused;
    if (!GetDiskFreeSpaceExW(windows, &avail, &size, &unused)) return -1;
    s->disk_total = (int64_t)size.QuadPart;
    s->disk_used = (int64_t)(size.QuadPart - unused.QuadPart);
    return 0;
}

// ---- Processes ----

typedef struct {
    uint64_t start_time, memory, cpu_time;
    double cpu; // percent of one core
    uint32_t pid, count;
    wchar_t name[MAX_PATH];
    wchar_t path[1024];
} Proc;

typedef struct {
    uint64_t start_time, memory;
    double cpu;
    uint32_t pid, count;
} LmProc;

typedef struct { uint32_t pid; uint64_t start_time, cpu_time; } Prev;

static Proc *procs;
static size_t proc_count, proc_cap;
static Prev *prevs;
static size_t prev_count;
static uint64_t prev_at;

static int by_cpu(const void *a, const void *b) {
    double x = ((const Proc *)a)->cpu, y = ((const Proc *)b)->cpu;
    return x < y ? 1 : x > y ? -1 : 0;
}
static int by_memory(const void *a, const void *b) {
    uint64_t x = ((const Proc *)a)->memory, y = ((const Proc *)b)->memory;
    return x < y ? 1 : x > y ? -1 : 0;
}

static uint64_t now_100ns(void) {
    ULONGLONG t;
    QueryUnbiasedInterruptTime(&t);
    return t;
}

// Reads every process this user may query, optionally folding rows that run the same executable.
// Returns the row count, sorted by CPU or memory; has_cpu is 0 until there is a recent baseline.
int32_t lm_processes(uint32_t grouped, uint32_t sort_cpu, uint32_t *has_cpu) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    uint64_t now = now_100ns(), elapsed = prev_at ? now - prev_at : 0;
    // Averaging over a long gap would be misleading; start fresh instead.
    if (elapsed > 50000000ULL) { elapsed = 0; prev_count = 0; }

    proc_count = 0;
    PROCESSENTRY32W entry = {.dwSize = sizeof entry};
    for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry)) {
        if (entry.th32ProcessID == 0) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!h) continue;
        FILETIME created, exited, kernel, user;
        PROCESS_MEMORY_COUNTERS_EX2 mem = {0};
        if (proc_count == proc_cap) {
            size_t cap = proc_cap ? proc_cap * 2 : 512;
            Proc *grown = realloc(procs, cap * sizeof *grown);
            if (!grown) { CloseHandle(h); break; }
            procs = grown;
            proc_cap = cap;
        }
        Proc *p = &procs[proc_count];
        memset(p, 0, sizeof *p);
        if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
            // Private working set is Task Manager's "Memory"; older builds only have the full one.
            if (GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS *)&mem, sizeof mem)) {
                p->memory = mem.PrivateWorkingSetSize;
            } else if (GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS *)&mem, sizeof(PROCESS_MEMORY_COUNTERS))) {
                p->memory = mem.WorkingSetSize;
            }
            p->pid = entry.th32ProcessID;
            p->count = 1;
            p->start_time = ft(created);
            p->cpu_time = ft(kernel) + ft(user);
            DWORD len = 1024;
            if (!QueryFullProcessImageNameW(h, 0, p->path, &len)) p->path[0] = 0;
            wcsncpy_s(p->name, MAX_PATH, entry.szExeFile, _TRUNCATE);
            size_t n = wcslen(p->name);
            if (n > 4 && _wcsicmp(p->name + n - 4, L".exe") == 0) p->name[n - 4] = 0;
            for (size_t i = 0; elapsed && i < prev_count; i++) {
                if (prevs[i].pid == p->pid && prevs[i].start_time == p->start_time && p->cpu_time >= prevs[i].cpu_time) {
                    p->cpu = (double)(p->cpu_time - prevs[i].cpu_time) / (double)elapsed * 100;
                    break;
                }
            }
            proc_count++;
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    *has_cpu = elapsed && prev_count;

    Prev *next = realloc(prevs, (proc_count + 1) * sizeof *next);
    if (next) {
        prevs = next;
        for (size_t i = 0; i < proc_count; i++) {
            prevs[i] = (Prev){procs[i].pid, procs[i].start_time, procs[i].cpu_time};
        }
        prev_count = proc_count;
        prev_at = now;
    }

    if (grouped) {
        size_t kept = 0;
        for (size_t i = 0; i < proc_count; i++) {
            size_t j = 0;
            // Without a path, only rows with the same name and no path are the same program.
            while (j < kept && (_wcsicmp(procs[j].path, procs[i].path) || _wcsicmp(procs[j].name, procs[i].name))) j++;
            if (j == kept) {
                if (kept != i) procs[kept] = procs[i];
                kept++;
                continue;
            }
            procs[j].cpu += procs[i].cpu;
            procs[j].memory += procs[i].memory;
            procs[j].count++;
            // The oldest process stands for the group.
            if (procs[i].start_time < procs[j].start_time) {
                procs[j].start_time = procs[i].start_time;
                procs[j].pid = procs[i].pid;
            }
        }
        proc_count = kept;
    }
    qsort(procs, proc_count, sizeof *procs, sort_cpu ? by_cpu : by_memory);
    return (int32_t)proc_count;
}

static int32_t utf8(const wchar_t *s, uint8_t *out, size_t out_n) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, (char *)out, (int)out_n, NULL, NULL);
    return n > 0 ? n - 1 : -1;
}

int32_t lm_process_at(uint32_t i, LmProc *out) {
    if (i >= proc_count) return -1;
    Proc *p = &procs[i];
    *out = (LmProc){p->start_time, p->memory, p->cpu, p->pid, p->count};
    return 0;
}

int32_t lm_process_text(uint32_t i, uint32_t path, uint8_t *out, size_t out_n) {
    if (i >= proc_count) return -1;
    return utf8(path ? procs[i].path : procs[i].name, out, out_n);
}

// ---- This PC ----

static int32_t tailscale_ip(uint8_t *out, size_t out_n) {
    ULONG size = 32 * 1024;
    IP_ADAPTER_ADDRESSES *all = malloc(size);
    if (all && GetAdaptersAddresses(AF_INET, 0, NULL, all, &size) == ERROR_BUFFER_OVERFLOW) {
        free(all);
        all = malloc(size);
    }
    int32_t rc = -1;
    if (all && GetAdaptersAddresses(AF_INET, 0, NULL, all, &size) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = all; a && rc < 0; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp) continue;
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
                struct sockaddr_in *in = (struct sockaddr_in *)u->Address.lpSockaddr;
                // Tailscale assigns from 100.64.0.0/10.
                if ((ntohl(in->sin_addr.s_addr) & 0xFFC00000u) != 0x64400000u) continue;
                if (inet_ntop(AF_INET, &in->sin_addr, (char *)out, out_n)) rc = (int32_t)strlen((char *)out);
                break;
            }
        }
    }
    free(all);
    return rc;
}

// 0 = computer name, 1 = CPU name, 2 = Tailscale IPv4, 3 = roaming app data folder.
int32_t lm_info(uint32_t what, uint8_t *out, size_t out_n) {
    wchar_t text[512] = {0};
    DWORD size = sizeof text;
    switch (what) {
    case 0: {
        DWORD chars = 512;
        return GetComputerNameExW(ComputerNameDnsHostname, text, &chars) ? utf8(text, out, out_n) : -1;
    }
    case 1:
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                         L"ProcessorNameString", RRF_RT_REG_SZ, NULL, text, &size)) return -1;
        return utf8(text, out, out_n);
    case 2:
        return tailscale_ip(out, out_n);
    case 3: {
        PWSTR dir = NULL;
        int32_t rc = SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &dir) == S_OK ? utf8(dir, out, out_n) : -1;
        CoTaskMemFree(dir);
        return rc;
    }
    }
    return -1;
}

// ---- Console input ----
// A thread blocks on stdin so the socket loop never does.

static CRITICAL_SECTION input_lock;
static char input_line[256];
static int input_state; // 0 = waiting, 1 = line ready, 2 = closed
static HANDLE input_taken;

static DWORD WINAPI read_input(LPVOID unused) {
    (void)unused;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    char line[256];
    size_t n = 0;
    for (;;) {
        char c;
        DWORD got = 0;
        if (!ReadFile(in, &c, 1, &got, NULL) || got == 0) break;
        if (c == '\r') continue;
        if (c != '\n') {
            if (n < sizeof line - 1) line[n++] = c;
            continue;
        }
        line[n] = 0;
        n = 0;
        EnterCriticalSection(&input_lock);
        memcpy(input_line, line, sizeof line);
        input_state = 1;
        LeaveCriticalSection(&input_lock);
        WaitForSingleObject(input_taken, INFINITE);
    }
    EnterCriticalSection(&input_lock);
    input_state = 2;
    LeaveCriticalSection(&input_lock);
    return 0;
}

void lm_attach_console(void) {
    // The GUI subsystem supplies no console of its own. Preserve pipes for scripting.
    if (!GetStdHandle(STD_INPUT_HANDLE)) AttachConsole(ATTACH_PARENT_PROCESS);
}

int32_t lm_input_start(void) {
    SetConsoleOutputCP(CP_UTF8);
    InitializeCriticalSection(&input_lock);
    input_taken = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 0, read_input, NULL, 0, NULL);
    if (!thread) return -1;
    CloseHandle(thread);
    return 0;
}

// The next typed line's length, -1 when there is none yet, or -2 once stdin has closed.
int32_t lm_input_line(uint8_t *out, size_t out_n) {
    int32_t rc = -1;
    EnterCriticalSection(&input_lock);
    if (input_state == 1) {
        size_t n = strlen(input_line);
        if (n > out_n) n = out_n;
        memcpy(out, input_line, n);
        rc = (int32_t)n;
        input_state = 0;
        SetEvent(input_taken);
    } else if (input_state == 2) {
        rc = -2;
    }
    LeaveCriticalSection(&input_lock);
    return rc;
}
