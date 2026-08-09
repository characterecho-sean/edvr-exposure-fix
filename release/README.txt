EDVR - per-eye brightness fix for Elite Dangerous: Odyssey in VR
================================================================

WHAT IT FIXES

With a star or other bright light source visible to one eye and not the other,
that eye goes noticeably dimmer than its partner. It is most obvious near a
star: turn slightly and one eye's whole view darkens while the other stays
bright.

The cause is that Elite computes auto-exposure separately for each eye. Because
your eyes are ~65 mm apart, one can see the star while the other cannot -- so
one measures a much higher peak brightness, stops down, and darkens everything
in that eye. The other does not.

EDVR makes both eyes use one exposure result. Measured on a held view: the two
eyes' brightness differed by about 1.5 stops without the fix and about 0.4 with
it. What remains is the glow around the star in the eye that can actually see
it, which is correct and should not be removed.


INSTALL

1. Close Elite Dangerous.
2. Copy d3d11.dll and edvr.ini into the folder containing
   EliteDangerous64.exe, normally:

   %LOCALAPPDATA%\Frontier_Developments\Products\elite-dangerous-odyssey-64

   (Paste that into Explorer's address bar.)
3. Start the game as usual.

Press SCROLL LOCK in game to toggle the fix on and off. Look at a star with one
eye dimmed and press it; the difference is immediate.


UNINSTALL

Delete d3d11.dll and edvr.ini. That is the whole of it. Nothing else was
changed and nothing else is left behind, apart from a small edvr_logs folder
you can also delete.

Frontier's launcher may remove d3d11.dll by itself when it verifies the install.
That is not a problem -- it has simply uninstalled EDVR. Copy the file back.


WHAT IT DOES AND DOES NOT DO

Does:
  - Load alongside the game as a d3d11.dll proxy, forwarding every call to
    Windows' real d3d11.dll. This is the same approach EDHM has used for years.
  - Issue one extra Direct3D copy per frame, so both eyes tonemap from the same
    exposure value.

Does not:
  - Modify, patch or write to the game's memory or any game file.
  - Touch the network, your account, or anything the server sees. The change is
    purely how frames are drawn on your machine.
  - Interact with anti-cheat in any way.
  - Read or change gameplay state of any kind.


GAME UPDATES

The fix finds its target by what the pass does, not by which build compiled it.
It looks for a compute dispatch that writes a small buffer of exposure state and
a tiny parameter strip, and that runs exactly twice per frame -- once per eye.
Both halves must hold for five consecutive frames before it touches anything.

That matters because the obvious alternative, pinning a shader's bytecode hash,
breaks on every game update: a hash identifies one compiled shader and changes
whenever the shaders are rebuilt. Detecting the shape should survive updates
that a hash would not.

If the shape ever stops matching, the fix does nothing, the game stays stock,
and the log says so in as many words. If it ever matches the wrong pass, it
still checks that the two resources are the same kind and size before copying,
and the log names the shader it settled on so you can pin it in edvr.ini.

Developed against game build 330683 (4.4.0.3). A different build is expected,
not a problem; the log records which one you are on.


RUNNING ALONGSIDE EDHM OR RESHADE

EDHM and ReShade also work by becoming d3d11.dll, so only one of them can have
that filename in the game folder at a time. To run both:

1. Rename the other mod's d3d11.dll to something else, e.g. d3d11_chain.dll.
2. Put EDVR's d3d11.dll in its place.
3. In edvr.ini, under [d3d11], set real_dll = d3d11_chain.dll

EDVR loads that file instead of Windows' own d3d11.dll and forwards every call
through it, so both mods stay in the chain. This needs a restart of the game; it
is read once at load, not hot-reloaded like the rest of edvr.ini.

This has NOT been tested against a live EDHM or ReShade install. What is tested:
EDVR reads real_dll and loads what it names, and a name it cannot load writes
edvr_FATAL.txt and falls back to Windows' own copy rather than failing. The log
records which DLL is actually being forwarded to -- check that first if it does
not work.


IF SOMETHING GOES WRONG

Delete d3d11.dll. The game returns to stock immediately.

If you report a problem, include edvr_logs\edvr_gfx_*.log. It is plain text --
open it in Notepad and paste the whole thing. It records your game build, which
shader the fix settled on, and whether it engaged.


ANTIVIRUS

A DLL that sits next to a game executable and intercepts graphics calls looks,
structurally, like something worth flagging. Some scanners will. The source is
published so you can read exactly what it does and build it yourself:

   https://github.com/characterecho-sean/edvr-exposure-fix


LICENCE

MIT. Not affiliated with, endorsed by, or supported by Frontier Developments plc
or Valve Corporation. Elite Dangerous is a trademark of Frontier Developments
plc.

Modifying the game client is not something Frontier endorses. Use at your own
discretion.

If Frontier asks for this to come down, it comes down. No argument, no mirrors.
