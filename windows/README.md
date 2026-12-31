# LogMac Companion for Windows

Shares this PC's CPU, memory and disk use, and its top processes, with paired LogMac devices.
It speaks the same protocol as LogMac's own sharing, so the PC appears next to your Macs.

Blood 0.0.28 handles messages and connections. The Windows adapter in `native/win.c` uses CNG (`bcrypt.dll`) for X25519,
HKDF, HMAC, SHA-256 and random bytes, DPAPI for stored tokens, and Win32 for the counters.

## Build

Needs Blood 0.0.28 and the Visual Studio 2022 C++ Build Tools with Clang.

```bat
cd windows
set "BLOOD_CC=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin\clang.exe"
blood check
blood lint
blood test --engine native
blood build -o logmac.exe
```

## Use

1. Start the companion as your normal Windows desktop user. For Tailscale, use
   `logmac.exe --listen <this-PC-Tailscale-IPv4>`. Leave the console open. Running
   without `--listen` binds all IPv4 interfaces. The default TCP port is 47474.
2. Type `p` to open pairing for five minutes. On the viewer choose **Add computer**
   (or **Add Mac** on macOS) and enter the PC's address.
3. Verify the six digits match. Confirm on the viewer and type `y` on the PC.
   Type `n` to cancel. Pair each viewer independently.

Paired viewers reconnect when the companion is running. Type `l` to list devices,
`r 1` to remove the first one, and `q` to exit. Pairing tokens are protected with
Windows DPAPI in the user's roaming LogMac app data directory.

Use a Windows Firewall rule scoped to the installed executable, the Tailscale interface,
the PC's local Tailscale address, TCP port 47474 and the individual viewer IPs.
Keep other inbound traffic blocked. The protocol signs process lists and close requests
but does not encrypt the stream itself. Use Tailscale for transport encryption.

## Closing an app

Each connection starts read-only. To enable normal close for the first paired viewer,
type `allow 1` while that viewer is connected. Type `deny 1` to revoke. Disconnecting
also drops that permission. Only grant it to a known device.

The companion checks the request signature, counter, recent list, process ID and start
time. The Windows adapter in `native/close.c` limits requests to the same user and
interactive session. It posts a normal close request to a visible top-level window.
An app may ask to save or decline. Services, forced termination, and closing a whole
group of helpers are unsupported.

## Limits

- Enter the PC address manually. There is no Bonjour advertisement.
- No GPU or temperature readings. Only processes visible to this Windows account are sampled.
- The companion runs in a console. There is no tray icon or automatic startup.
