PCVR - Arma Reforger in a VR headset, in real 3D and with head look
PALEHORSE, version 0.7.4 (30 December 2026). Test version.


WHAT IT IS
  PCVR_Control.exe: the window. It checks what is needed, starts everything and holds the settings.
  PCVR_Viewer.exe: shows the game's monitor in the headset. The window starts it for you.
  Neither touches the game itself. The picture is read from the monitor the way OBS does it, and head movement goes to
  OpenTrack on this PC. Nothing goes online.


WHAT YOU NEED
  - Windows 10 or 11 and a headset that works with PC games: Pimax, or anything SteamVR, Meta Quest Link, Virtual Desktop
    or Varjo supports. Only the Pimax 8KX has been tested so far.
  - The game's monitor plugged into the same graphics card as the headset. 3840 x 2160 is best, 2560 x 1440 works.
    PCVR Control can switch the resolution for you, see MONITOR RESOLUTION.
  - OpenTrack (free). PCVR Setup installs it and sets it up: https://github.com/opentrack/opentrack/releases
    If you already have it, that one is used. Your own profiles stay as they are.
  - PALEHORSE - VR MOD on the server you join. Your game downloads it by itself.


FIRST START
  1. Start your headset's own software and check that it shows the headset.
  2. Open PCVR Control. If a check is not OK, the button next to it fixes it, after asking you.
  3. Press START. The headset picture starts, then the game opens.
  4. In the game, sit down or stand still and press F6 for 3D. Look straight ahead and press "Centre view" if needed.
  The first start measures the headset. The VR mod uses that from the next time 3D goes on (press F6 twice).


MONITOR RESOLUTION
  A sharper picture in the headset needs a high resolution on the monitor, but other games run faster on a lower one.
  Monitor during VR  START switches the game's monitor to this. "Do not change" leaves it alone.
  after VR           What it goes back to. "What it was before" is right for most people.
  It goes back when you press STOP, close PCVR Control or the headset picture ends by itself. If both programs were ended by
  force, open PCVR Control once. Restarting the PC puts it back too, because the VR resolution is never saved in Windows.
  Close the game before you press STOP. Otherwise its window may keep the higher resolution.
  No 3840 x 2160 in the list on a 2560 x 1440 monitor: switch on Virtual Super Resolution (AMD) or DSR (NVIDIA) in the
  graphics driver, then open PCVR Control again.


PICTURE AND HEAD MOVEMENT
  Contrast           Lifts shapes out of haze and flat light, in the whole picture. 0 = off. It marks nothing and nobody.
  Sharpening         Makes edges crisper. Too much makes leaves and grass shimmer.
  Size               Pixels per eye. "Auto" (far left) keeps the sharpness of the game's picture without wasting graphics
                     memory. Higher is heavier on the graphics card.
  Leaning            Moves the camera in the game as far as your head really moves, within limits (VR mod 0.7.0 or newer).
                     OpenTrack must pass X, Y and Z on, as PCVR Setup sets it up.
  Zoom               Hold the game's focus button in 3D: the sharp middle is magnified, the edges stay as they are. 1x to 5x,
                     set in the game under Settings > VR (4x and 5x: VR mod 0.7.1 or newer).
  VR controllers     Experimental and off unless you switch it on in the game under Settings > VR. On foot only.


BATTLEYE
  BattlEye has not approved this program. It ran for 52 minutes on a server with BattlEye switched on, without a kick. That is
  one test on one PC, not a promise. On servers with BattlEye you use it at your own risk: a kick or a ban would hit your account.


IF SOMETHING IS WRONG
  No headset found            Its own software must show it as connected. Try another entry under "Headset software".
  Picture but no head look    OpenTrack must be tracking (see the checks). If it is, restart the game.
  Head look the wrong way     In OpenTrack: Options > Output, invert that axis.
  Flat screen in the headset  A menu is open, or 3D is off: F6.
  View off to one side        Look straight ahead and press "Centre view", or bind "VR Centre View" in the game
                              (key bindings, VR mod 0.7.1 or newer). "VR Set Centre" also keeps the camera position
                              you have at that moment as the centre.
  Picture lags                Lower "Render scale" or "Size", or set a frame limit of a third or half of the headset's rate.
  Headset at 14 fps           It fell asleep. Pick it up.
  Monitor still at VR size    Open PCVR Control: it puts it back. Otherwise restart the PC, or use Windows Settings > Display.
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
  PCVR_Screen.log                    when the monitor's resolution was switched
  PCVR_Screen_saved.txt              only there while it is switched: what to go back to
  Reports\                          saved reports
  The game's folder gets one file: profile\PalehorseVR\headset.cfg (what your headset shows, for the VR mod).
