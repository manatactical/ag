# Feature requests worth doing

Picked from the open upstream issues (apohl79/audiogridder, checked 2026-12-21).
Ranked by user value against effort. Each one fits the existing architecture.

## Status on branch `mana` (2026-12-21, built but not run against a live server)

- **Done:** #968, #1027 (common chain prefix is kept, the rest reloads), #1387 (bind error names the port holder, "Test Connections..." in the plugin's server menu), #1084, #1147, #1119, #1212 / #1193 (plugin window offset), #1111 / #1112 (monitor window can be dragged; the position is not kept across restarts).
- **Partly done:** #1260 (native save dialog that remembers the last folder; no Cmd/Ctrl-N, the DAW owns that key), #233 (bind address for the server; mDNS still answers on all interfaces).
- **Open:** #1214, #1215, #1345, #1194 (display chooser).

## Tier 1: high value, small to medium effort

### 1. Bypass missing plugins instead of muting the chain (#968)
- **What users hit:** when one plugin in a chain is missing on the server (for example, a session opened in another studio), the whole AG insert goes silent.
- **What to do:** let audio pass through the missing slot and mark it in the UI. Keep its saved state, so it loads again on a server that has the plugin.
- **Why:** this is the most common pain when moving sessions between studios, and the change is contained.

### 2. Reload only what changed when loading a preset (#1027)
- **What users hit:** loading a preset, from AG or from the DAW, reloads the whole chain even when the same plugins are already loaded. The DAW stalls for seconds.
- **What to do:** compare the preset's chain with the loaded one, plugin by plugin. Where the plugin matches, send only its state (`setStateInformation`). Load and unload only the slots that differ.
- **Why:** this is the biggest practical slowdown in day-to-day use.

### 3. Connection diagnostics (#1387, also #1455, #1458, #1306)
- **What users hit:** reporters spend days unable to tell a firewall block from a port conflict or a failed mDNS discovery.
- **What to do:**
  - On the plugin side, show a "Test connection" result per server: mDNS seen yes/no, TCP port reachable yes/no.
  - On the server side, make the bind error name the process holding the port. `Server::checkPort` already looks this process up on Windows.
- **Why:** several open "bug" reports are really network setup problems. This turns them into a message users can act on.

### 4. Load VST3 `.vstpreset` presets (#1214)
- **What users hit:** the presets menu lists only JUCE "programs". Many VST3 plugins, Plugin Alliance for example, keep their factory presets as `.vstpreset` files, so the menu is empty for them.
- **What to do:**
  - On the server, scan the plugin's standard preset folders for `.vstpreset` files.
  - List them in the existing Presets submenu.
  - Load the chosen one with `VST3PluginFormat::setStateFromVSTPresetFile`.

### 5. Copy and paste plugin settings, A to B (#1215, #1028, part of #970)
- **What to do:**
  - Copy a slot's state, which is already serialized as `settings` in the chain state, and paste it into another slot of the same plugin, including a slot in another AG instance.
  - Add "Copy A to B" to the existing A/B feature.
- **Why:** the state blob already exists, so this is mostly UI work.

### 6. Fixed total latency target (#1345)
- **What to do:** add an option that sets AG's total reported latency to a fixed value (1024, 2048 and so on) and pads internally, instead of adding the buffer on top of the plugins' latency.
- **Why:** it makes DAW delay compensation predictable when the chain changes, and the rest of the session no longer shifts.

## Tier 2: quality of life, small

| # | Request | Note |
|---|---|---|
| #1084 | Save the extended screen-capture area in the DAW session | Add a field to the plugin state |
| #1147 | Setting to enable all instrument output channels by default | One config default |
| #1260 | Preset dialog: Cmd/Ctrl-N, focus on the name field, remember the last folder | UI only |
| #1194 / #1212 / #1193 | Server: choose the display and default position for plugin windows, keep popups inside the capture area | Server settings plus `ProcessorWindow` placement |
| #233 | Choose the network interface for the server and mDNS | Helps setups with several NICs or a Thunderbolt bridge (#1458) |
| #1119 | Ask before the first full plugin scan | Startup dialog |
| #1111 / #1112 | Movable monitor window that can stay open | UI |

## Not recommended now (large scope or platform work)

- **Linux server (#214), LV2 (#375), Windows on ARM (#1167), iOS AUv3 (#1228), 32-bit bridging (#986):** each one is a new platform or plugin format to build and maintain.
- **ASIO, Dante or direct audio input/output (#1159, #983), generic sidechain (#667), multi-port MIDI (#1287):** each changes the audio transport or the routing model.
- **Offline rendering (#1143), oversampling (#1216):** these would need host offline-mode plumbing through the network protocol.
- **ACL server (#931), standalone client (#1355):** these are new products, not features.

## Mislabeled: actually a bug

- **#1170:** the plugin search window iterates the processor's plugin-type list without a lock (`Plugin/Source/PluginSearchWindow.cpp`, `updateTree`). It is a crash risk. Fixed on branch `mana`: the plugin list is now copied under a mutex.
