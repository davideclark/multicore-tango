"""The C64's keyboard as USB usage codes, at the places its core has the keys (fpga64_keyboard.vhd), not where a PC keyboard shows them."""
SHIFT = 0xE1
KEYS = {c: (0x04 + i, 0) for i, c in enumerate("ABCDEFGHIJKLMNOPQRSTUVWXYZ")}
KEYS |= {c: (0x1E + i, 0) for i, c in enumerate("1234567890")}
KEYS |= {" ": (0x2C, 0), "\n": (0x28, 0), ",": (0x36, 0), ".": (0x37, 0), "/": (0x38, 0), ":": (0x33, 0), ";": (0x34, 0),
         "-": (0x2D, 0), "+": (0x2E, 0), "*": (0x30, 0), "@": (0x2F, 0), "=": (0x43, 0),
         "!": (0x1E, 1), '"': (0x1F, 1), "#": (0x20, 1), "$": (0x21, 1), "%": (0x22, 1), "(": (0x26, 1), ")": (0x27, 1),
         "<": (0x36, 1), ">": (0x37, 1), "?": (0x38, 1)}
# Loads the disk's first program and starts it: R, shift-U (short for RUN) and Enter wait in the C64's own keyboard buffer until the
# load is done. Typing RUN after a guessed time loses letters: the C64 hardly looks at its keyboard while it loads (user saw "UN").
RUN = 'POKE631,82:POKE632,213:POKE633,13:POKE198,3:LOAD"*",8,1'
HOLD_S, GAP_S = 0.06, 0.04      # it looks at its keyboard 50 or 60 times a second
