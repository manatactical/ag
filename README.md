<div align="center">

<img src="images/banner.svg" width="100%" alt="AG2">

**Run your audio plugins on another computer.<br>Use them as if they were on yours.**

![Plugin: macOS 15+](https://img.shields.io/badge/plugin-macOS_15%2B-black?logo=apple)
![Server: Windows 10+](https://img.shields.io/badge/server-Windows_10%2B-0078D6)
![License: MIT](https://img.shields.io/badge/license-MIT-green)

[Features](#features) · [Requirements](#requirements) · [Getting started](#getting-started) · [Settings](#server-settings) · [AG2 vs AudioGridder](#ag2-vs-audiogridder)

</div>

---

Heavy instruments and effects can overload the computer you make music on. AG2
hands that work to a second computer on your network.

```mermaid
flowchart LR
    A["<b>Your Mac</b><br>DAW + AG2 plugin"]
    B["<b>Windows server</b><br>runs the heavy plugins"]
    A -- "audio, MIDI, mouse, keys" --> B
    B -- "processed audio, plugin window" --> A
    style A fill:#ff5fa2,stroke:#b8266a,color:#1b1340
    style B fill:#3ee6c4,stroke:#118a73,color:#1b1340
```

<div align="center">
<img src="images/plugin.jpg" width="800" alt="Remote plugin windows open inside a DAW">
<br>
<sub>Remote plugins inside a DAW (screenshot from AudioGridder)</sub>
</div>

> [!NOTE]
> AG2 is built from AudioGridder. The programs, plugins and config files still
> carry the **AudioGridder** name.

## Features

| | |
|---|---|
| **Effects and instruments** | Effects, instruments and MIDI effects run on the server |
| **Plugin chains** | Stack several remote plugins on one track |
| **Real plugin windows** | See and control them from your DAW, or use the simple editor |
| **Automation** | Control remote plugin settings from your DAW |
| **In time** | Latency compensation and adjustable buffer size |
| **Full audio** | 32/64 bit, multichannel, sidechain, multiple instrument outputs |
| **Easy setup** | Finds servers on your network, or add one by address |
| **Presets and A/B** | Save whole chains and compare two versions of a sound |
| **Tidy plugin menu** | Search, recents, grouping by maker or category |
| **Crash protection** | Plugins can run isolated, per chain or one by one |
| **Hidden windows** | A [virtual monitor](#virtual-monitor-windows) keeps them off the server's screen |
| **Clipboard sync** | Text copied on the server arrives on your computer |

## Requirements

| | System | Plugin formats |
|---|---|---|
| **Plugin** | macOS 15 or newer (tested on arm64) | VST3, AudioUnit |
| **Server** | Windows 10 or newer (64 bit) | Hosts VST3 and LV2 |

VST2 and AAX are off by default and need their own SDKs. The macOS server does
not build at the moment.

> [!WARNING]
> The connection has **no encryption and no password**. Use AG2 only on a network
> you trust, and never make the server reachable from the internet.

## Getting started

There are no AG2 installers yet, so you build it from source.

1. **Get the tools:** CMake 3.22 or newer and a C++20 compiler.
2. **Build:** follow the [development guide](DEVELOP.md) for the macOS plugin and the Windows server.
3. **Start the server** on the second computer.
4. **Add the plugin** to a track in your DAW, pick your server and load a plugin.

## Server settings

Most options are in the server's settings window.

<details>
<summary><b>Config file reference</b></summary>

<br>

Settings are stored as JSON in `audiogridderserver.cfg`
(`audiogridderserver<id>.cfg` for server ID 1 and up), in
`%APPDATA%\AudioGridder` on Windows or `~/.audiogridder` elsewhere. The file is
read at startup.

| Setting | What it does |
|---|---|
| `AllowedHosts` | Client addresses that may connect, e.g. `["192.168.1.*"]`. `*` and `?` are wildcards. Empty (default) allows everyone. The server's own machine is always allowed. |
| `LoadPluginTimeoutMS` | Time allowed to load a plugin when each plugin is isolated (default 15000, minimum 5000). The DAW plugin's config has the same setting. For slow plugins raise both: the shorter one wins. |
| `ClipboardSync` | Send copied text to your computer while a plugin window is open (default `true`). |
| `FakeDisplay` | ID of the virtual monitor for plugin windows. Empty (default) uses the main monitor. |

</details>

<a id="virtual-monitor-windows"></a>

<details>
<summary><b>Virtual monitor (Windows)</b></summary>

<br>

Plugin windows can open on a monitor that does not physically exist. Your mouse
and keyboard go straight to them, and the server's mouse pointer does not move.

1. Under Settings, Screen Capturing, "Fake Display", pick
   "Install virtual monitor...".
2. Confirm the Windows prompts (admin rights and the driver installation).
3. Save.

You can use another virtual display driver instead: add one monitor, extend the
desktop to it (do not duplicate), keep your real monitor as the main one and pick
it under "Fake Display". 100% scaling works best.

Good to know:

- If the monitor is missing, plugin windows do not open.
- A server without a real monitor works too, the virtual one is its main display
  then.
- Several plugin windows can be open at once. They are placed next to each other
  on the 4K monitor. If there is no space left, a new one does not open and you
  get a message.
- It has no effect when screen capturing is turned off.
- Title bars and scroll bars drawn by Windows, and drag and drop, do not react.
- A plugin may still open a separate dialog on the main display.
- The bundled monitor stays on permanently. The server keeps it diagonally at a
  corner of your monitors, so the mouse does not wander onto it.
- The fullscreen view and extra capture space show neighbouring plugin windows,
  and clicks there reach them.
- Someone at the server can still get the mouse onto it through that corner, but
  cannot see it there.

</details>

## AG2 vs AudioGridder

Same core idea and features. AG2 is mostly modernisation, stability and security
work, compared with the AudioGridder source code as of March 2024.

<details>
<summary><b>Show the comparison</b></summary>

<br>

| Area | AudioGridder | AG2 |
|---|---|---|
| Plugin runs on | macOS 10.7+, Windows 7+, Linux | macOS 15+ (tested on arm64) |
| Server runs on | Windows 7+, macOS 10.7+ | Windows 10+ |
| Plugin formats | VST2, VST3, AAX, AudioUnit | VST3, AudioUnit (VST2 and AAX off by default) |
| Foundations | Older JUCE, Boost | JUCE 9.0.7, FFmpeg 9, no Boost |
| Access control | None | List of allowed computers (off by default) |
| Invisible plugin windows | No | Virtual monitor (Windows) |
| Clipboard sync | Always on | Can be switched off |
| Screen streaming | Older capture | Newer Windows capture, smaller images on "High" |
| Audio reliability | Dropouts and lost notes or settings in some cases | Many of these fixed, better offline bounce |
| Accessibility | Limited | Keyboard access and screen reader names |
| Builds and tests | Manual | Automated builds, many more tests |

Some Windows changes, including the virtual monitor, have been compile-checked
but not yet tested on Windows.

</details>

## Contributing

Pull requests are welcome. Start with the [development guide](DEVELOP.md).

## Credits and license

AG2 is based on [AudioGridder](https://github.com/apohl79/audiogridder), created
by Andreas Pohl. MIT license, see [COPYING](COPYING).

The Windows server bundles the
[Virtual Display Driver](https://github.com/VirtualDrivers/Virtual-Display-Driver)
(MIT license, see [LICENSE](Server/Resources/VirtualDisplayDriver/LICENSE)).
