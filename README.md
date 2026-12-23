# AudioGridder

AudioGridder is a network bridge for audio and MIDI that allows for offloading
the DSP processing of audio plugins to remote computers. This can come in handy
when mixing complex projects or running CPU intensive instruments for instance.
AudioGridder comes with a plugin and a server: run the server on a remote machine
and connect your DAW using the AudioGridder plugin. This allows you to add remote
insert chains or instruments into your DAW's signal paths. The DSP code of the
loaded remote plugins is executed on the remote machine and the remote plugin
UIs are streamed over the wire.

For more information, please visit
[https://audiogridder.com](https://audiogridder.com).

<p align="left">
<img src="https://audiogridder.com/wp-content/uploads/2021/03/diagram-gray.png" width="500" />
</p>

# Help / Bugs / Ideas

Please report bugs, discuss ideas or ask questions in the
[discussions](https://github.com/apohl79/audiogridder/discussions) area!
Issues will only be created as a result of a discussion going forward.

:point_right: **Note: Please do NOT create issues. Please create discussion threads.**

:exclamation: You have to follow [the bug reporting guide](https://audiogridder.com/bug-reports/) when reporting bugs!

# Installation

Build from source as described below. The installers in the
[download](https://audiogridder.com/download/) section of the website are the
upstream releases.

# Building

Requires CMake 3.22 or newer and a C++20 compiler. FFmpeg and libwebp come from
[vcpkg](https://vcpkg.io), JUCE 9.0.7 is fetched and patched by CMake. The
[development guide](DEVELOP.md) has the complete commands for the macOS plugin
(`-DAG_WITH_SERVER=OFF`) and the Windows server (`-DAG_WITH_PLUGIN=OFF`).

# Features

- Effect, Instrument and MIDI effect plugins
- Latency compensation
- 32/64 bit float processing
- Audio over network
- Midi over network
- Unlimited remote effect plugin chains
- Streaming of plugin UIs
- Local control of remote plugin UI's
- Generic Plugin Parameter Editor
- Automation

# Compatibility

- Plugin: VST3 and AudioUnit on macOS 15 or newer (built and tested on arm64).
  VST2 and AAX are switched off by default and need their SDKs.
- Server: Windows 10 or newer (x64). It hosts VST3 and LV2 plugins, VST2 only if
  built with the VST2 SDK.
- The macOS server does not build at the moment: with the macOS 15 target,
  `Server/Source/Screen.mm` uses screen capture calls that no longer exist.

# Network security

The protocol has no encryption and no authentication. Run the server only on a
trusted LAN and never expose it to the internet.

# Server settings

The server reads `audiogridderserver.cfg` (`audiogridderserver<id>.cfg` for
server ID 1 and up) from `%APPDATA%\AudioGridder` on Windows and from
`~/.audiogridder` elsewhere. It is JSON and read at startup.

- `AllowedHosts`: list of client addresses that may connect, `*` and `?` are
  wildcards, for example `["192.168.1.*"]`. Empty (default) allows every
  address, the local machine is always allowed. Also in the server settings.
- `LoadPluginTimeoutMS`: how long loading a plugin may take with per-plugin
  isolation, in milliseconds (default 15000, minimum 5000). The DAW plugin has
  its own setting with the same name and default in its config file. For plugins
  that load slowly raise both, the shorter one wins.
- `ClipboardSync`: send text copied on the server to the client while a plugin
  editor is open (default `true`). Also in the server settings.
- `FakeDisplay`: ID of the virtual monitor for the plugin windows, see below.
  Pick it in the server settings. Empty (default) uses the primary monitor.

## Fake display (Windows)

Plugin windows can open on a virtual monitor, so that nobody at the server sees
them. The client's mouse and keyboard then go straight to these windows and the
server's own mouse cursor does not move.

1. Install a signed virtual display driver on the server and add one monitor.
2. In the Windows display settings extend the desktop to it (do not duplicate)
   and keep your real monitor as the main display. 100% scaling works best.
3. Select the monitor under Settings, Screen Capturing, "Fake Display".

If the monitor is missing, plugin windows do not open. The setting has no effect
in the modes without capturing. Limits: title bars and scroll bars drawn by
Windows and drag and drop do not react, and a plugin may still open a separate
dialog on the main display. Anybody at the server can move the real mouse to the
virtual monitor, but they can't see it there.

# Donations

AudioGridder is free. If you use it, please consider supporting the project:

[![paypal](https://www.paypalobjects.com/en_US/i/btn/btn_donateCC_LG.gif)](https://www.paypal.com/cgi-bin/webscr?cmd=_s-xclick&hosted_button_id=MF9TGYY8P8GG4)
[![donorbox](https://d1iczxrky3cnb2.cloudfront.net/button-small-blue.png)](https://donorbox.org/audiogridder?default_interval=o)

# Contributing

Pull requests are welcome! Please follow the
[development guide](DEVELOP.md)
if you'd like to contribute to the project and to get started.

# License

MIT, see [COPYING](COPYING). AudioGridder was created by Andreas Pohl.
