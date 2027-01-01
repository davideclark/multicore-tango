# What each core sends over HDMI (2027-01-01)

From the public sources and our notes, not measured on a board; our builds may differ in details. TV = a friend's fairly old Panasonic (`for-android.md`, entry F).

| Core | Picture | Pixel clock | How standard | On that TV |
|---|---|---|---|---|
| BBC Micro, Master | 720 x 576, 50 Hz | 27 MHz | very close to 576p | Master: steady after a replug of the HDMI plug. BBC Micro: snow, no replug tried in HDMI mode |
| Atom | not confirmed | 27 MHz, going by the core family | not checked | blank, only tried in DVI mode |
| Amiga, PAL | 720 x 576, 50 Hz | about 28.4 MHz | labelled 576p, 5% too fast, lines of 908 clocks instead of 864 | no signal |
| Amiga, NTSC | 720 x 480, 60 Hz | about 28.4 MHz | labelled 480p, 908 instead of 858 | no signal |
| Amiga 500 | should match the Amiga | should match | should match | not tried |
| **Amiga 500 test core, 27 MHz** (`for-android.md`, F) | 720 x 576, 49.5 Hz, 873 x 625 in all | 27 MHz | close to 576p, sent without a mode number | **Kickstart 1.3 screen, steady with test 4 (user)**; torn for about 30 s after a replug |
| C64 | 720 x 576, 50 Hz | 31.5 MHz | labelled 576p, 17% too fast, 1008 clocks a line | no signal |
| Rescue screen | 720 x 480, 60 Hz, DVI | 27 MHz | close to 480p | not seen |

- **Amiga, Screen:** Standard sends 720 dots a line, as labelled. Overscan (768) and Wide (832) send more, which some monitors refuse.
- **Acorns, Video:** HDMI or DVI. DVI has no sound and 540 lines instead of 576, and blanked that TV. It only acts when the core is loaded.
- The closer to 27 MHz, the better the chances on a TV. Upstream measured about 28.1 MHz as the most a Panasonic 4K TV takes (NanoMig issue 149).
