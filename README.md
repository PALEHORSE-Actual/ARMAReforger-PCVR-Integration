# ARMAReforger-PCVR-Integration
Arma Reforger PCVR integration. Allows your headset to be used in game, in stereoscopic 3D (Depth Perception), with head tracking! 
No current VR controller integration, no plans to add it yet either.
PCVR only, as I've no idea how to integrate it with PSVR. (Sorry :c)

Two parts work together: **PCVR Viewer**, the Windows program on this page, and the mod **PALEHORSE - VR MOD** in the game.

![PCVR Control](docs/pcvr-control.png)

- The VR mod draws one picture per eye on your monitor. PCVR Viewer shows that picture in the headset, each half to its own eye.
- Your head movement goes to OpenTrack, and from there into the game.
- The headset is measured by itself, so there are no numbers to look up for your model.
- No injection: the viewer reads the monitor the way OBS does. It does not touch the game's files or memory, and nothing goes online.
- Mouse, keyboard, joystick and HOTAS stay as they are.

> **Test version.** Only the Pimax 8KX has been tried so far. Other headsets were only checked with their numbers, not with a real headset.

> **BattlEye has not approved this program.** Use it in single player, or on your own server without BattlEye.

---

## What you need

- Windows 10 or 11
- A headset that works with PC games: Pimax, or anything SteamVR, Meta Quest Link, Virtual Desktop or Varjo supports
- The game's monitor plugged into the **same graphics card** as the headset. 3840 x 2160 is best, 2560 x 1440 works
- [OpenTrack](https://github.com/opentrack/opentrack/releases) (free)
- PALEHORSE - VR MOD, in the game and on the server you join. It is not on the Workshop yet

## Install

1. Download the ZIP from **Releases** on the right side of this page.
2. Extract it to any folder.
3. Open `PCVR_Control.exe`. The program is not signed, so Windows may warn: **More info** > **Run anyway**.

## Use

1. Start your headset's own software and check that it shows the headset.
2. Open `PCVR_Control.exe` and work through the checks. A button next to a line fixes it, after asking you.
3. Press **START**. The headset picture starts, then the game opens.
4. In the game press **F6** for 3D. Look straight ahead and press **Centre view** if needed.

The first start measures the headset. The mod uses that from the next time 3D goes on: press F6 twice.

| Keys (hold Ctrl + Alt) | |
|---|---|
| R | Centre view |
| O | Stream view on / off |
| T | Steady picture on / off |
| M | Next mode |
| P | Pause head movement |
| S | Swap eyes |
| Arrow keys | Picture size and distance |
| Q | Stop the headset picture |

## Streaming

**Open stream view** shows a normal flat picture in a window on your second monitor. Capture the window "PCVR Pilot View" in OBS or Discord. Do not minimise it.
While 3D is off it shows everything on the game's monitor, **also your desktop**.

## Troubleshooting

| Problem | Fix |
|---|---|
| No headset found | Its own software must show it as connected. Try another entry under "Headset software". |
| Picture, but no head look | OpenTrack must be tracking, see the checks. |
| Head look goes the wrong way | OpenTrack: Options > Output, invert that axis. |
| Flat screen in the headset | A menu is open, or 3D is off: F6. |
| The picture lags | Lower "Render scale" or "Size", or set a frame limit. |
| Headset at 14 fps | It fell asleep. Pick it up. |
| Anything else | Press **Save report** and send the file. It leaves out player names, server addresses and your Windows user name. |

---

## Build it yourself

Needs [Zig](https://ziglang.org/download/) (built with 0.17.1). Nothing else to install, the OpenXR headers are included.

- Windows: `build.bat`
- Linux: `./build.sh`

Both programs end up in the folder `out`.

| Folder | What is in it |
|---|---|
| `src/pcvr_viewer.cpp` | The viewer: OpenXR, monitor capture, drawing, head movement to OpenTrack |
| `src/pcvr_control.cpp` | The window: checks, start and stop, settings, report |
| `src/pcvr_shared.h` | What the two programs tell each other |
| `package` | The files that go next to the programs in a release |
| `include/openxr` | OpenXR headers by The Khronos Group |

---

Made by PALEHORSE, with Claude (Anthropic).

**Licence:** free to use, change and build on. Credit PALEHORSE and Claude (Anthropic) with a link back here, don't claim it as your own work, and keep it free. See [LICENSE](LICENSE). Questions: [Discord](https://discord.gg/sdQYmhNSUz).

This project is not affiliated with or authorised by Bohemia Interactive a.s. Arma Reforger and Bohemia Interactive are trademarks of Bohemia Interactive a.s.
