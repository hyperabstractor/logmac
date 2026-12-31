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

Start the companion in your normal Windows desktop session. The default mode is a
single notification icon. For Tailscale, use `logmac.exe --listen <this-PC-Tailscale-IPv4>`.
Without `--listen` it binds all IPv4 interfaces. The default TCP port is 47474.

- Click the monitor icon (check the hidden icons arrow if needed) for live CPU,
  memory and system disk gauges. Readings refresh every two seconds. Click outside
  or press Escape to dismiss. Starting the app again opens the existing popover.
- Choose **Devices** to see paired viewers, their connection state, and permission
  controls. Choose **Remove pairing** to revoke a viewer and close its connections.
- Right-click the icon for the same controls or **Quit LogMac**.

### Pair a viewer

1. Click **Pair device** to open pairing for five minutes.
2. On the viewer choose **Add computer** (or **Add Mac** on macOS) and enter the PC’s address.
3. Compare the six digits on the two screens. Confirm on both only if they match.
   Pair each viewer independently.

Paired viewers reconnect when the companion is running. The Windows UI only receives
display data, never pairing tokens. Tokens are protected with Windows DPAPI in the
user’s roaming LogMac app data directory.

For a terminal session, pass `--console`. Type `p` to start pairing, `stop` to stop,
`y` or `n` to confirm or reject, `l` to list devices, `r 1` to remove the first device
and `q` to exit.

Use a Windows Firewall rule scoped to the installed executable, the Tailscale interface,
the PC's local Tailscale address, TCP port 47474 and the individual viewer IPs.
Keep other inbound traffic blocked. The protocol signs process lists and close requests
but does not encrypt the stream itself. Use Tailscale for transport encryption.

## Closing an app

Pairings start read-only. In the tray, choose **Devices** → the paired viewer →
**Can quit apps** to grant or revoke permission, even while the viewer is offline.
The setting survives reconnects and restarts. Removing or replacing the pairing
clears the grant. In console mode, use `l` to check permissions and `allow 1` or
`deny 1` to change the first viewer’s permission.

The companion checks the request signature, counter, recent list, process ID and start
time. The Windows adapter in `native/close.c` limits requests to the same user and
interactive session. It posts a normal close request to a visible top-level window.
An app may ask to save or decline. Services, forced termination, and closing a whole
group of helpers are unsupported.

## Limits

- Enter the PC address manually. There is no Bonjour advertisement.
- No GPU or temperature readings. Only processes visible to this Windows account are sampled.
- Automatic startup is not configured.

## Windows tray checks

From the windows directory, compile the standalone test with the same Clang used for Blood.

```bat
"%BLOOD_CC%" -Wall -Wextra -Werror -O2 tests\tray_test.c -fuse-ld=lld -luser32 -lshell32 -lgdi32 -ldwmapi -o tray_test.exe
tray_test.exe
tray_test.exe --shell
```

The first invocation draws sample panels at 100%, 150% and 200%. The second requires
an interactive Windows desktop. It briefly registers its own test icon and checks its
popover and action handling without touching the companion’s network or pairings.
