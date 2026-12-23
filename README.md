# AG2

**Run your audio plugins on another computer, and use them as if they were on yours.**

Heavy instruments and effects can overload the computer you make music on. AG2
moves that work to a second computer on your network. You add the AG2 plugin to a
track in your DAW, pick a plugin from the other machine, and play. Audio and MIDI
travel there and back, and the remote plugin's window shows up on your screen.

AG2 has two parts:

- **Server:** runs on the computer that does the heavy work (Windows).
- **Plugin:** runs inside your DAW (macOS).

> AG2 is built from AudioGridder. The programs, plugins and config files still
> carry the **AudioGridder** name.

## Main features

### Use remote plugins

- **Effects, instruments and MIDI effects**, all running on the server.
- **Plugin chains:** stack several remote plugins on one track.
- **See and control the real plugin window** from your DAW, with mouse and keyboard.
- **Simple editor:** adjust plugin settings without streaming the window.
- **Automation:** control remote plugin settings from your DAW.

### Sound and timing

- **Latency compensation**, so remote tracks stay in time.
- **32 and 64 bit audio.**
- **Multichannel, sidechain and multiple instrument outputs.**
- **Adjustable buffer size**, to trade delay for stability.

### Everyday comfort

- **Finds servers on your network** automatically, or add one by address.
- **Presets:** save a whole plugin chain and reload it, or make it the default.
- **A/B compare** two versions of a plugin's settings.
- **Organised plugin menu:** search, recents, and grouping by maker or category.
- **Zoomable interface**, from 50% to 200%.
- **Statistics and monitor windows** to see how things are running.

### On the server

- **Crash protection:** plugins can run isolated, per chain or one by one.
- **Invisible plugin windows:** open them on a virtual monitor, so nobody at the
  server sees them.
- **Clipboard sync:** text copied on the server arrives on your computer.
- **Access list:** choose which computers may connect.

## What you need

| Part   | System                              | Plugin formats          |
|--------|-------------------------------------|-------------------------|
| Plugin | macOS 15 or newer (tested on arm64) | VST3, AudioUnit         |
| Server | Windows 10 or newer (64 bit)        | hosts VST3 and LV2      |

VST2 and AAX are off by default and need their own SDKs. The macOS server does
not build at the moment.

## Important: security

The connection has **no encryption and no password**. Use AG2 only on a network
you trust, and never make the server reachable from the internet.

## Getting started

There are no AG2 installers yet, so you build it from source. You need CMake 3.22
or newer and a C++20 compiler. The [development guide](DEVELOP.md) has the exact
commands for the macOS plugin and the Windows server.

## Server settings

Most options are in the server's settings window. They are stored as JSON in
`audiogridderserver.cfg` (`audiogridderserver<id>.cfg` for server ID 1 and up),
in `%APPDATA%\AudioGridder` on Windows or `~/.audiogridder` elsewhere, and read
at startup.

| Setting | What it does |
|---|---|
| `AllowedHosts` | Client addresses that may connect, e.g. `["192.168.1.*"]`. `*` and `?` are wildcards. Empty (default) allows everyone. The server's own machine is always allowed. |
| `LoadPluginTimeoutMS` | Time allowed to load a plugin when each plugin is isolated (default 15000, minimum 5000). The DAW plugin's config has the same setting. For slow plugins raise both: the shorter one wins. |
| `ClipboardSync` | Send copied text to your computer while a plugin window is open (default `true`). |
| `FakeDisplay` | ID of the virtual monitor for plugin windows. Empty (default) uses the main monitor. |

### Virtual monitor (Windows)

Plugin windows can open on a monitor that does not physically exist. Your mouse
and keyboard go straight to them, and the server's mouse pointer does not move.

1. Install a signed virtual display driver on the server and add one monitor.
2. In Windows display settings, extend the desktop to it (do not duplicate) and
   keep your real monitor as the main one. 100% scaling works best.
3. Pick it under Settings, Screen Capturing, "Fake Display".

Good to know:

- If the monitor is missing, plugin windows do not open.
- It has no effect when screen capturing is turned off.
- Title bars and scroll bars drawn by Windows, and drag and drop, do not react.
- A plugin may still open a separate dialog on the main display.
- Someone at the server can move their mouse onto the virtual monitor, but cannot
  see it there.

## Contributing

Pull requests are welcome. Start with the [development guide](DEVELOP.md).

## Credits and license

AG2 is based on [AudioGridder](https://github.com/apohl79/audiogridder), created
by Andreas Pohl. MIT license, see [COPYING](COPYING).
