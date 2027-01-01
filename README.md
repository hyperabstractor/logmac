# LogMac

LogMac shows live stats and processes from paired Macs and Windows PCs on your Mac, iPhone or iPad.

| Platform | What it does | Build instructions |
| --- | --- | --- |
| macOS | Monitor this Mac from the menu bar, share stats and view paired computers | [Swift and SwiftUI](#build-and-run) |
| iPhone and iPad | View paired computers and request a normal app quit | [Xcode project](#logmac-for-iphone-and-ipad) |
| Windows | Share PC stats and processes, manage permissions and see local stats in the tray | [Blood and Win32](windows/README.md#build) |

Each platform builds independently. The Apple apps share the [remote protocol](Sources/LogMac/Remote/RemoteProtocol.swift).
The Windows companion implements it in [Blood](windows/protocol.blood).

## Mac menu bar

<table align="center">
  <tr>
    <td align="center"><img src="docs/screenshot.png" width="260" alt="LogMac's menu bar item and popover, showing CPU temperature, CPU, GPU, memory, disk, and network usage, and a remote Mac mini connected over Tailscale"></td>
    <td align="center"><img src="docs/screenshot2.png" width="260" alt="The same popover while the remote Mac mini's CPU is at 95%: its card shows a red CPU bar, and the menu bar shows MINI · CPU 95%"></td>
    <td align="center"><img src="docs/screenshot3.png" width="260" alt="The Memory process list, with helpers grouped under their app and a right-click menu offering Quit Cursor and Force Quit Cursor"></td>
  </tr>
  <tr>
    <td align="center">All quiet</td>
    <td align="center">A remote Mac over its CPU alert level</td>
    <td align="center">Process list: right-click to quit</td>
  </tr>
</table>

- **Menu bar:** CPU temperature, always shown, plus four status dots for CPU, GPU, RAM, and SSD. When a metric
  stays over its alert level, the dots expand into mini bars with a label such as `RAM 91%`, then collapse again
  once it's calm.
- **Popover:** per-metric bars with alert markers, network rates, and settings (display mode, alert levels, °F,
  open at login).
- **Processes:** click CPU or Memory for the top processes, with helpers grouped under their app.
  Right-click a process to Quit or Force Quit it.
- **Remote Macs:** watch your other Macs' stats over the local network or Tailscale. Their alerts show in your
  menu bar, e.g. `AIR · RAM 91%`.

## Mac requirements

- macOS 14 or later, Apple Silicon (temperatures come from Apple Silicon sensors)
- To build from source: a Swift 6 toolchain. Use Xcode or the standalone Command Line Tools.
  If the standalone macOS 27 tools lack the SwiftUI macro plug-in, the build script
  uses their bundled macOS 26 SDK when available.

## Install

1. Download `LogMac-<version>.zip` from the [latest release](https://github.com/hyperabstractor/logmac/releases/latest).
2. Unzip it and move `LogMac.app` to `/Applications`.
3. Open it. LogMac isn't notarized (that needs a paid Apple Developer account), so macOS says it can't verify the
   app. Go to **System Settings → Privacy & Security** and click **Open Anyway**, or clear the quarantine flag:

   ```bash
   xattr -dr com.apple.quarantine /Applications/LogMac.app
   ```

Each release lists the zip's SHA-256; check it with `shasum -a 256 LogMac-<version>.zip`.

## Build and run

```bash
./scripts/build-app.sh && open build/LogMac.app
```

This builds `build/LogMac.app` (release, ad-hoc signed). To move it to another Mac, copy the app over; if it arrived
by AirDrop or download, clear the quarantine flag as in [Install](#install).

`./scripts/release.sh` builds `build/LogMac-<version>.zip` for a GitHub release and prints its SHA-256. The version
comes from `Resources/Info.plist`.

`LogMac --dump` prints every temperature sensor and one stats sample, which helps when a chip reports odd values.

## Watching other Macs

1. On the Mac to watch, open the popover → Settings → turn on **Share this Mac's stats** → **Pair new Mac**.
2. On your Mac, choose **Add Mac**, pick it from the list (or type its Tailscale name or IP), and click **Pair**.
3. Both Macs show the same 6-digit code. Check they match and click **Codes match: Pair** on both.

After that the Macs reconnect by themselves over the LAN (via Bonjour) or Tailscale, preferring the LAN. Pairing
works in one direction; pair the other way too to watch both.

Pairing is numeric comparison with commitments, like Bluetooth LE Secure Connections: an X25519 key exchange, where
the sharing Mac commits to its nonce before seeing the other's, so a machine in the middle can't make the two codes
match. The resulting token never crosses the network; later connections answer an HMAC challenge with it. The
protocol is described at the top of `Sources/LogMac/Remote/RemoteProtocol.swift`.

### Security notes

- After pairing, traffic over the LAN is plain TCP: anyone on the network can read the stats, and an active attacker
  could inject messages after authentication. Traffic over Tailscale is encrypted by WireGuard. Running the
  connection over TLS with the pairing token as a pre-shared key is a planned follow-up.
- Pairings are stored in `~/Library/Application Support/LogMac/pairings.json`, readable only by your user.
- Sharing is off by default, and the Bonjour advertisement contains only a random ID, the Mac model, and its chip.

## Private APIs

LogMac uses a few undocumented macOS APIs, so a macOS update could break parts of it:

- `IOHIDEventSystemClient` for temperature sensors (`Sources/SensorsC/sensors.c`)
- `responsibility_get_pid_responsible_for_pid` to group helper processes under their app (`Sources/SensorsC/process.c`)
- `IOAccelerator` performance statistics for GPU usage

The process list shows only processes running as you; system processes need admin rights.

## Tests

The Command Line Tools ship neither XCTest nor Swift Testing, so the pairing checks run from a debug-only entry
point:

```bash
swift run LogMac --selftest
```

It pairs Macs over loopback and checks matching codes and tokens, confirm ordering, busy and cancel handling,
old clients and servers, a tampered commit or reveal, an early `welcome`, and a relay in the middle.

## LogMac for iPhone and iPad

Open [the mobile project](iOS/LogMac.xcodeproj) in Xcode, select the LogMac scheme,
choose your development team and run on iOS or iPadOS 17 or later. Both device layouts
use the same SwiftUI app and share the Mac viewer’s networking, pairing and process code.

1. On the Mac, enable **Share this Mac’s stats** and select **Pair new Mac**.
   On Windows, right-click the LogMac tray icon and choose **Pair device**.
2. In the mobile viewer, allow local network access, tap **Add computer**, and choose a
   nearby Mac or enter a local or Tailscale address. IPv4 and DNS names accept a custom
   port, such as `studio.local:47474`.
3. Confirm that the six digits match on both screens before approving. Each phone or
   tablet pairs separately. Connections pause in the background and resume when active.
4. Tap **CPU** or **Memory** to inspect the busiest processes. The group switch folds
   app helpers together. CPU usage is measured per core.
5. To let this device quit apps, enable **Can quit apps** for that viewer on the Mac.
   On Windows, open LogMac from the tray and choose **Devices** → the viewer →
   **Can quit apps**. The setting stays with that pairing until revoked. Tap the close
   icon on a process and confirm the displayed app, PID and computer. Only a normal quit
   is requested. Check the host for save prompts. Removing a computer on the mobile
   device forgets its local pairing. Revoke the viewer on the host to remove its access.

Use Tailscale for private transport. Process names and stats can be visible to other
participants on an unencrypted network. The app does not collect phone or tablet metrics.

### Testing

Run the LogMac scheme’s ViewerTests on an iPhone and iPad simulator. The suite uses a
loopback peer with temporary pairings and a fictional process to check code comparison,
authentication, live sampling, CPU and memory navigation, cancellation, signed Quit,
simulated power actions and read-only mode. Run `swift run LogMac --selftest` on the Mac for the host-side checks.

## Sleep and Wake

Power access starts off for every viewer, including viewers that can quit apps.

1. On each computer to control, open LogMac settings on the Mac or **Devices** in
   the Windows tray. Enable **Can control power** for the specific paired viewer.
2. Connect from that viewer while the computer is awake. LogMac learns its network
   adapter address from a signed reply. When the viewer reconnects after a revocation,
   it discards that address.
3. For an iPhone, iPad or off-site Mac, keep another Mac awake on the target’s LAN.
   Pair that Mac with the viewer and enable **Can relay wake requests** for that
   viewer in the helper’s LogMac settings. This allows the viewer to send Wake-on-LAN
   packets on the helper’s LAN. The helper can keep its own power permission off.
4. Choose **Sleep** on the computer card and confirm. On a Mac, expand the row first.
   Sleep interrupts work and may disconnect remote sessions. Check the wake path
   before sleeping a computer you cannot reach in person.
5. When the computer is offline, choose **Wake** and select an awake helper on the
   same network. A Mac on that network can use **On this network** directly.
   A successful send means the packet left the sender. Look for live stats to confirm
   that the computer is back.

Enable network wake in the target’s system settings. Ethernet is preferable. Support
varies by hardware, network, sleep mode and power source. A sleeping helper cannot
relay requests. LogMac cannot determine from a lost connection whether the host is
asleep or simply unreachable.

### Power protocol

Peers advertise `power-v1`. Authenticated requests and replies carry a counter,
a binary payload and a signature bound to the current connection. The host checks
the viewer’s current permission before every action. Status and sleep use one-byte
commands. A relay request contains only the wake command and a six-byte unicast
hardware address. The helper constructs a fixed magic packet and sends it to the
primary LAN broadcast address on UDP port 9. Use a trusted network or Tailscale.
Wake-on-LAN itself does not authenticate senders. Revoking permission in LogMac
cannot prevent someone who knows a hardware address from using other wake tools.

## License

[MIT](LICENSE)
