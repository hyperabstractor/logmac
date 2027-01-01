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
Keep other inbound traffic blocked. The protocol signs process lists, close requests and power
requests but does not encrypt the stream itself. Use Tailscale for transport encryption.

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

## Sleep and wake

Power control is off for every pairing until you turn it on, and is separate from
**Can quit apps**. In the tray, choose **Devices** → the paired viewer →
**Can control power**, even while the viewer is offline. In console mode, use
`allow-power 1` or `deny-power 1`. The setting survives reconnects and restarts.
Removing or replacing the pairing clears it.

A viewer with this permission can:

- **Put this PC to sleep.** The companion checks the request signature and counter, replies,
  waits a second, checks the permission again, and then asks Windows for normal sleep. It never
  hibernates, forces, shuts down or restarts. Save your work first: Windows doesn't
  ask open apps for confirmation.
- **Learn the address that wakes it.** This is the hardware address of the connected wired
  Ethernet port. If there are several, the one with a gateway is used. Wi-Fi, Bluetooth,
  Tailscale and other virtual adapters are never offered. Viewers without the permission
  don't receive it.

If Windows can't sleep, the viewer is told at once. If Windows refuses after the reply was
sent, the reason is printed in console mode and the tray shows a notification on this PC.
Viewers are disconnected whenever the PC resumes, and reconnect on their own, so a request
that was delayed by the sleep can't put the PC back to sleep.

The sleeping PC can't run LogMac, so something else on its local network has to send the
magic packet: a Mac on the same network, or one that is allowed to relay it. This companion
doesn't relay wake packets. Wake-on-LAN also has to be enabled in the PC's firmware and in the
Ethernet adapter's driver settings. LogMac doesn't check or change either.

## Limits

- Enter the PC address manually. There is no Bonjour advertisement.
- No GPU or temperature readings. Only processes visible to this Windows account are sampled.
- Automatic startup is not configured.
- Sleep needs a PC with the S3 sleep state (`powercfg /a` lists it). On PCs that only have
  Modern Standby (S0), sleep requests are answered as failed.
- A wake address needs a wired connection. Ports in a network team or bridge are not handled specially.

## Power checks

`blood test` covers signatures, permissions, replay, scheduling and a full request over a loopback
connection. It replaces the suspend call with a fake. The native adapter has its own test, which
also replaces the suspend call and doesn't link the library that provides it. Neither puts the PC to sleep.

```bat
"%BLOOD_CC%" -Wall -Wextra -Werror -O2 tests\power_test.c -fuse-ld=lld -liphlpapi -ladvapi32 -o power_test.exe
power_test.exe
```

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
