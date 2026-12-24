# The Commodore 64's files on the SD card

The card is the master copy; no launcher needs another one (user, 2026-12-24).

- **`C64/`: the games.** Every `.crt`, `.d64`, `.g64`, `.prg` is a game; files with the same name are one game in several forms (played: cartridge, else disk, else program). The file name is the title: there is no other list. A new file goes
  there as `adding.tmp`, is read back and then renamed; the Pico refuses a rename onto a name that exists, so nothing is overwritten.
- **`Launcher/c64/pictures/`: one picture per game,** `<title>.<stamp>.webp`. `<title>`: lower case, everything but `A-Z a-z 0-9 space ! & ' ( ) , + - _ .` as `%XX` (UTF-8). `<stamp>`: the first 8 hex digits of the SHA-1 of the file. At most 960 pixels on the
  long side; up to 400 pixels lossless (every C64 pixel stays). The folder's list alone tells a launcher what is new: a name it doesn't have. Changing a picture: the new file first (as `adding.tmp`, renamed), then the old one is deleted. If two
  launchers do that at once two files can stay: all launchers show the last by name, and the next change removes both.
- **`Launcher/c64/originals/`: the first picture of a game,** moved there (same name) when it is changed or removed for the first time; later ones are deleted. "Original picture" moves it back.
- **`Launcher/c64/removed/`: games removed with the Android app** (moved, not deleted; same name again: ` (2)`). The web launcher keeps its copies on the PC. To have one back: move it to `C64/`.
- The Pico's `ls` names 128 files at most ("OK 128 more"), and the web launcher reads the folders with it: for a big collection it must change to FTP, as the app does.
- Whether the card may be used: always while the C64 or the Amiga runs; while an Acorn runs that shares the card, too, except that a write restarts the Atom.
