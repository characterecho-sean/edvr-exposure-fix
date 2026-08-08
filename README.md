# EDVR — per-eye brightness fix for Elite Dangerous: Odyssey in VR

With a star or other bright light source visible to one eye and not the other,
that eye goes noticeably dimmer than its partner. It is most obvious near a
star: turn slightly and one eye's whole view darkens while the other stays
bright.

Elite computes auto-exposure **separately for each eye**. Because your eyes are
a few centimetres apart, one can see the star while the other cannot — so one
measures a much higher peak brightness, stops down, and darkens everything in
that eye. The other does not. The result is binocular rivalry: two eyes
disagreeing about how bright the world is, which is uncomfortable and hard to
unsee once you have noticed it.

EDVR makes both eyes use one exposure result.

Measured on a held view at a star: the two eyes' background brightness differed
by about **1.5 stops** without the fix and about **0.4** with it. What remains is
the glow around the star in the eye that can actually see it, which is correct
and should not be removed.

## Install

1. Close Elite Dangerous.
2. Copy `d3d11.dll` and `edvr.ini` into the folder containing
   `EliteDangerous64.exe`, normally
   `%LOCALAPPDATA%\Frontier_Developments\Products\elite-dangerous-odyssey-64`.
3. Start the game.

Press **Scroll Lock** in game to toggle the fix. Look at a star with one eye
dimmed and press it — the difference is immediate.

**Uninstall:** delete those two files. That is all of it.

## What it does, and does not do

It loads alongside the game as a `d3d11.dll` proxy, forwarding every call to
Windows' real `d3d11.dll`, and issues **one extra Direct3D copy per frame** so
both eyes tonemap from the same exposure value.

It does not modify, patch or write to the game's memory or any game file. It
does not touch the network, your account, or anything the server sees — the
change is purely how frames are drawn on your machine. It does not read or
change gameplay state, and it does not interact with anti-cheat.

## Game updates

The fix identifies one specific compiled shader. That identification will break
when Elite updates. When it does, EDVR checks the resource before touching it,
finds it is not what it expects, disables itself, and writes the reason to
`edvr_logs\`. It does not guess and it does not act on the wrong data.

So after an update the likely outcome is "the fix quietly stops working", not
anything worse. Verified against game build **330683 (4.4.0.3)**.

Frontier's launcher may also remove `d3d11.dll` when it verifies the install.
That is not a problem — it has simply uninstalled EDVR. Copy the file back.

## Build

Needs Visual Studio 2022 with the C++ workload, and Python. Python is used only
to read the export table of your system `d3d11.dll`, so the proxy exports
exactly what the original does rather than a hand-maintained list that rots.

```
build.bat
```

Produces `build\d3d11.dll`.

## Antivirus

A DLL that sits next to a game executable and intercepts graphics calls looks,
structurally, like something worth flagging. Some scanners will. The source is
here so you can read exactly what it does and build it yourself.

## Licence and standing

MIT — see [LICENSE](LICENSE).

Not affiliated with, endorsed by, or supported by Frontier Developments plc or
Valve Corporation. Elite Dangerous is a trademark of Frontier Developments plc.
Modifying the game client is not something Frontier endorses; use at your own
discretion.

**If Frontier asks for this to come down, it comes down.** No argument, no
mirrors. It exists because a rendering bug makes their game uncomfortable to
play in VR, and it stops existing the moment they would rather it did not.
