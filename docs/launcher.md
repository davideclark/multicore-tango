# Multicore launcher: what is decided

**Status 2026-12-22: not started; the user will say when.** Begin with a short plan for the user to look at.

## The user's design (2026-12-22)

- A new launcher for multicore boards. The launchers of amiga-tango and acorn-tango stay as they are.
- **First page: one button per system**, Amiga and Acorn now; Commodore 64 or Spectrum could follow.
- **Amiga** opens the same page as the existing Amiga launcher's landing page.
- Titles of different systems are not mixed, and there is no search across systems.
- **Play switches the board to the title's machine when needed**, then sets the title up and starts it.

Not decided: what the Acorn button opens (acorn-tango's launcher page is the obvious candidate); whether the launcher gets a folder here (assumed: `launcher/`) or a repo of its own.

## What it has to deal with

- **An Acorn restarts at every card access of the Pico.** No polling of the board, FTP or picture loading while an Acorn runs. amiga-tango's launcher polls: with it open, the Atom restarted every 5-15 s.
- **Leaving the Amiga stops it at once** (`machine <name>` waits half a second for the last card write), so unsaved work in a program is lost.
- `machine <name>` answers `OK: switching`, then the Pico restarts, so the connection drops; reconnect and check with `machine`. One command of the first test never took effect,
  probably because of a time limit of only 6 s on the Bluetooth call; with 25 s all worked.
- **Pictures:** the Pico takes 3 FTP connections at once and amiga-tango's launcher opens one per picture, so on a new board most stay blank. Use one shared connection, and retry.
  100 games in the list have no picture at all.
- amiga-tango's "added" label on 733 WHDLoad-only games confused the user: leave it out or say "WHDLoad only".
- `run_title.py` (in `tools/`) starts any Acorn title with acorn-tango's launcher code, switching machine first. On the Amiga side, amiga-tango's `web/server.py` sets up floppy and WHDLoad titles.
