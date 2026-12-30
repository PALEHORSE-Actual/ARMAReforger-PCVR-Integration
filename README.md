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

> **BattlEye has not approved this program.** It ran for 52 minutes on my own server with BattlEye switched on, without a kick. That is one test on one PC, not a promise. On servers with BattlEye you use it at your own risk: a kick or a ban would hit your account.

---

## What you need

- Windows 10 or 11
- A headset that works with PC games: Pimax, or anything SteamVR, Meta Quest Link, Virtual Desktop or Varjo supports
- The game's monitor plugged into the **same graphics card** as the headset. 3840 x 2160 is best, 2560 x 1440 works. PCVR Control can switch the resolution for you, see below
- PALEHORSE - VR MOD on the server you join. Your game downloads it by itself

## Install

1. Download **PCVR Setup.exe** from **Releases** on the right side of this page.
2. Open it and press **Install**. The program is not signed, so Windows may warn: **More info** > **Run anyway**.

That is all. The setup also downloads and installs [OpenTrack](https://github.com/opentrack/opentrack) (free, 200 MB, passes your head movement to the game) if you don't have it, and sets it up.

**Already have OpenTrack?** The setup finds it and uses it, without downloading or installing anything. Your profiles stay as they are: it only adds one called "PALEHORSE VR" for Arma Reforger, and asks first if you already have your own profile for the game. If your copy is in an unusual folder, it asks where.

To remove it: Windows Settings > Apps > PALEHORSE PCVR. OpenTrack has its own entry there.

### For server owners

Players can only use the 3D picture on servers that have the mod. Add it to `mods` in the server's config:

```json
{
  "modId": "6A8D57771419BE60",
  "name": "PALEHORSE - VR MOD"
}
```

It does nothing on the server itself, and players without a headset simply leave it off. For single player, get it from its [Workshop page](https://reforger.armaplatform.com/workshop/6A8D57771419BE60).

## Use

1. Start your headset's own software and check that it shows the headset.
2. Open **PCVR Control** from the desktop or the Start menu. If a check is not OK, the button next to it fixes it, after asking you.
3. Press **START**. The headset picture starts, then the game opens.
4. In the game press **F6** for 3D. Look straight ahead and press **Centre view** if needed.

The first start measures the headset. The mod uses that from the next time 3D goes on: press F6 twice.

### Picture and head movement

In PCVR Control:

| Setting | What it does |
|---|---|
| Contrast | Lifts shapes out of haze and flat light, in the whole picture. 0 is off. It marks nothing and nobody |
| Sharpening | Makes edges crisper. Too much makes leaves and grass shimmer |
| Size | Pixels per eye. **Auto** (far left) keeps the sharpness of the game's picture without wasting graphics memory |

In the game, under Settings > VR (needs mod version 0.7.0 or newer):

- **Leaning moves the camera** as far as your head really moves, within limits.
- **Zoom on the focus button**: hold it in 3D and the sharp middle is magnified 1.5x, 2x or 3x. The edges stay as they are.
- **Aim with VR controllers (experimental)**: off unless you switch it on. A first version for on foot only.

### Monitor resolution

A sharper picture in the headset needs a high resolution on the monitor, but other games run faster on a lower one. Under **Checks**, choose both:

- **Monitor during VR**: START switches the game's monitor to this. "Do not change" leaves it alone.
- **after VR**: what it goes back to. "What it was before" is right for most people.

It goes back when you press STOP, close PCVR Control or the headset picture ends by itself. If both programs were ended by force, open PCVR Control once. Restarting the PC puts it back too, because the VR resolution is never saved in Windows.

- **Close the game before you press STOP.** Otherwise its window may keep the higher resolution.
- The lists show what your monitor and graphics driver offer. If a 2560 x 1440 monitor has no 3840 x 2160 in the list, switch on **Virtual Super Resolution** (AMD) or **DSR** (NVIDIA) in the graphics driver, then open PCVR Control again.
- What was switched, and when, is in `PCVR_Screen.log`.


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
| Picture, but no head look | OpenTrack must be tracking, see the checks. If it is, restart the game. |
| Head look goes the wrong way | OpenTrack: Options > Output, invert that axis. |
| Flat screen in the headset | A menu is open, or 3D is off: F6. |
| The picture lags | Lower "VR render scale" in the game, or "Size" in PCVR Control, or set a frame limit. |
| The view is off to one side | Look straight ahead and press **Centre view**, or bind **VR Centre View** in the game (Settings > Keybindings, VR mod 0.7.1 or newer). **VR Set Centre** also keeps the camera position you have at that moment as the centre. |
| Headset at 14 fps | It fell asleep. Pick it up. |
| The monitor is still at the VR resolution | Open PCVR Control: it puts it back. Otherwise restart the PC, or set it in Windows under Settings > System > Display. |
| Anything else | Press **Save report** and send the file. It leaves out player names, server addresses and your Windows user name. |

---

## Build it yourself

Needs [Zig](https://ziglang.org/download/) (built with 0.17.1). Nothing else to install, the OpenXR headers are included.

- Windows: `build.bat`
- Linux: `./build.sh`

Both programs end up in the folder `out`. For the setup, install [Inno Setup](https://jrsoftware.org/isinfo.php) 6.7 or later afterwards and run `ISCC.exe installer\pcvr.iss`.

| Folder | What is in it |
|---|---|
| `src/pcvr_viewer.cpp` | The viewer: OpenXR, monitor capture, drawing, head movement to OpenTrack |
| `src/pcvr_control.cpp` | The window: checks, start and stop, settings, report |
| `src/pcvr_screen.h` | Switches the monitor's resolution and puts it back |
| `src/pcvr_shared.h` | What the two programs tell each other |
| `installer` | The setup: what it installs and how it gets OpenTrack |
| `package` | The files that go next to the programs in a release |
| `include/openxr` | OpenXR headers by The Khronos Group |

---

Made by PALEHORSE, with Claude (Anthropic).

**Licence:** free to use, change and build on. Credit PALEHORSE and Claude (Anthropic) with a link back here, don't claim it as your own work, and keep it free. See [LICENSE](LICENSE). Questions: [Discord](https://discord.gg/sdQYmhNSUz).

This project is not affiliated with or authorised by Bohemia Interactive a.s. Arma Reforger and Bohemia Interactive are trademarks of Bohemia Interactive a.s.
