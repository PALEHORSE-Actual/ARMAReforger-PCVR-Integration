PCVR - Arma Reforger in a VR headset, in real 3D and with head look
PALEHORSE, version 0.6.3 (27 December 2026). Test version.


WHAT IT IS
  PCVR_Control.exe: the window. It checks what is needed, starts everything and holds the settings.
  PCVR_Viewer.exe: shows the game's monitor in the headset. The window starts it for you.
  Neither touches the game itself. The picture is read from the monitor the way OBS does it, and head movement goes to
  OpenTrack on this PC. Nothing goes online.


WHAT YOU NEED
  - Windows 10 or 11 and a headset that works with PC games: Pimax, or anything SteamVR, Meta Quest Link, Virtual Desktop
    or Varjo supports. Only the Pimax 8KX has been tested so far.
  - The game's monitor plugged into the same graphics card as the headset. 3840 x 2160 is best, 2560 x 1440 works.
  - OpenTrack (free). PCVR Setup installs it and sets it up: https://github.com/opentrack/opentrack/releases
  - PALEHORSE - VR MOD on the server you join. Your game downloads it by itself.


FIRST START
  1. Start your headset's own software and check that it shows the headset.
  2. Open PCVR Control. If a check is not OK, the button next to it fixes it, after asking you.
  3. Press START. The headset picture starts, then the game opens.
  4. In the game, sit down or stand still and press F6 for 3D. Look straight ahead and press "Centre view" if needed.
  The first start measures the headset. The VR mod uses that from the next time 3D goes on (press F6 twice).


BATTLEYE
  BattlEye has not approved this program. It ran for 52 minutes on a server with BattlEye switched on, without a kick. That is
  one test on one PC, not a promise. On servers with BattlEye you use it at your own risk: a kick or a ban would hit your account.


IF SOMETHING IS WRONG
  No headset found            Its own software must show it as connected. Try another entry under "Headset software".
  Picture but no head look    OpenTrack must be tracking (see the checks). If it is, restart the game.
  Head look the wrong way     In OpenTrack: Options > Output, invert that axis.
  Flat screen in the headset  A menu is open, or 3D is off: F6.
  Picture lags                Lower "Render scale" or "Size", or set a frame limit of a third or half of the headset's rate.
  Headset at 14 fps           It fell asleep. Pick it up.
  Windows warns about the exe It is not signed. That is normal for a program nobody has bought a certificate for.
  Anything else               Press "Save report" and send the file. It holds settings, versions and errors, but no player
                              names, no server addresses and no Windows user name.


KEYS (hold Ctrl + Alt)
  R centre view    O stream view    T steady picture on/off    M next mode    P pause head movement
  S swap eyes      Arrow keys: picture size and distance       Q stop the headset picture


STREAMING
  Open the stream view (needs a second monitor) and capture the window "PCVR Pilot View" in OBS (Window Capture, method
  "Windows 10 (1903 and up)") or Discord. It may sit behind other windows, but do not minimise it.
  While 3D is off it shows everything on the game's monitor, also your desktop. Close it before you open anything private.


FILES
  PCVR_Viewer.ini, PCVR_Control.ini   settings
  PCVR_Viewer.log                    what happened last time
  Reports\                          saved reports
  The game's folder gets one file: profile\PalehorseVR\headset.cfg (what your headset shows, for the VR mod).
