# EDVR — per-eye brightness fix for Elite Dangerous: Odyssey in VR

> ### ⚠️ Superseded by [edvr-unofficial-patch](https://github.com/characterecho-sean/edvr-unofficial-patch)
>
> New work happens there, and it includes this fix plus two more. The releases
> below still work and stay downloadable, so existing links do not break.
>
> ### ⚠️ Do not use `[d3d11] real_dll` in v0.2.1
>
> The setting for running alongside EDHM or ReShade **crashes the game on
> startup**, immediately, before it can write a log. Reported by a user running
> ReShade 6.8.0 with EDHM v22.01.
>
> There were two causes, both since fixed **in the new repo, not here**: the
> other mod was loaded while Windows held the loader lock, and — separately —
> EDHM asks for `d3d11.dll` by name, gets EDVR back, and the two call each other
> until the stack runs out.
>
> **Leave `real_dll` empty and everything else in v0.2.1 works normally.** If you
> want EDHM or ReShade alongside, use
> [edvr-unofficial-patch](https://github.com/characterecho-sean/edvr-unofficial-patch),
> where it is confirmed working with EDHM (3Dmigoto 1.4.5).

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

## How it works

Three hooks on the Direct3D immediate context — `CSSetShader`,
`CSSetUnorderedAccessViews`, `Dispatch` — about 250 lines, all readable in one
sitting. When the exposure dispatch runs for the second eye, the fix issues a
`CopyResource` putting the first eye's exposure state over it.

That is the whole intervention. Everything else in the repo is the `d3d11.dll`
proxy plumbing needed to be present at all: forwarding every export to the real
DLL, config parsing, and a small log.

## Game updates

**The fix finds its target by what the pass does, not by which build compiled
it.** It looks for a compute dispatch that writes a small buffer of exposure
state and a tiny parameter strip, and that runs exactly twice per frame — once
per eye. Both halves must hold for five consecutive frames before it acts.

That matters because the obvious alternative, pinning a shader's bytecode hash,
breaks on every game update: a hash identifies one compiled shader and changes
whenever the shaders are rebuilt. Detecting the shape should survive updates
that a hash would not.

If the shape ever stops matching, the fix does nothing and says so in
`edvr_logs\`. If it ever matches the wrong pass, it still verifies that the two
resources are the same kind and size before copying, and the log names the
shader it settled on so you can pin it in `edvr.ini`.

Developed against game build **330683 (4.4.0.3)**.

Frontier's launcher may also remove `d3d11.dll` when it verifies the install.
That is not a problem — it has simply uninstalled EDVR. Copy the file back.

## Running alongside EDHM or ReShade

EDHM and ReShade also work by becoming `d3d11.dll`, so only one of them can
have that filename in the game folder at a time. To run both:

1. Rename the other mod's `d3d11.dll` to something else, e.g. `d3d11_chain.dll`.
2. Put EDVR's `d3d11.dll` in its place.
3. In `edvr.ini`, set `[d3d11] real_dll = d3d11_chain.dll`.

EDVR loads that file instead of Windows' own `d3d11.dll` and forwards every
call through it, so both mods stay in the chain. Requires a restart of the game;
this is read once at load, not hot-reloaded like the rest of `edvr.ini`.

**Not tested against a live EDHM or ReShade install.** What is tested: EDVR
reads `real_dll` and loads what it names, and a name it cannot load writes
`edvr_FATAL.txt` and falls back to the system copy rather than failing. Whether
the other mod then behaves depends on it exporting the full d3d11 surface — if
anything is missing, the log says how many exports did not resolve. The log also
records which DLL is actually being forwarded to, which is the first thing to
check if this does not work.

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
