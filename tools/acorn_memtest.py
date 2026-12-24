"""Memory test for an Acorn core on Multicore-1: types a small program into the machine over WiFi, the result is on the screen.

  python tools/acorn_memtest.py beeb|master|electron|atom [flash image]      (--show: only print the program)

It switches to the machine, resets it and starts 200 passes: checksums of the ROMs in memory against the flash image, and a new
pattern through the RAM. Every number after PASS must stay 0. Run it after every new Acorn core: starting and reading the card don't
show memory faults (2026-12-22). Typing takes one to three minutes; don't use the launcher meanwhile. "Mistake" or "No such
variable" is usually a lost key: run it again. Ends by itself with DONE."""
import os
import re
import socket
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.dont_write_bytecode = True
from launcher.acorn import pico as P     # noqa: E402

BASE = 0x5D0000                                                   # the packed Acorn ROMs (docs/flash-layout.md)
SLOTS = {"beeb": (0x00000, [4, 7, 8, 14, 15]), "master": (0x14000, [4, 7, 8, 9, 10, 11, 12, 13, 14, 15]),
         "atom": (0x3C000, list(range(8))), "electron": (0x5C000, [0, 1, 2, 3, 4, 10, 11, 12, 13, 14, 15])}


def atom_code():
    """D8.. = sum #C000-#FFFF to #81, write and compare #3000-#7FFF with pattern ?#87, errors to #86"""
    code=bytearray(); lab={}; fix=[]

    def b(*x):
        code.extend(x)

    def br(op, l):
        b(op, 0)
        fix.append((len(code) - 1, l))
    b(0xD8,0xA9,0,0x85,0x81,0x85,0x82,0x85,0x83,0x85,0x86,0xA8,0xA9,0xC0,0x85,0x84)
    lab['L']=len(code); b(0xB1,0x83,0x18,0x65,0x81,0x85,0x81); br(0x90,'N'); b(0xE6,0x82); lab['N']=len(code); b(0xC8); br(0xD0,'L'); b(0xE6,0x84); br(0xD0,'L')
    b(0xA9,0x30,0x85,0x84); lab['X']=len(code); b(0x98,0x45,0x84,0x45,0x87,0x91,0x83,0xC8); br(0xD0,'X'); b(0xE6,0x84,0xA5,0x84,0xC9,0x80); br(0xD0,'X')
    b(0xA9,0x30,0x85,0x84); lab['Z']=len(code); b(0x98,0x45,0x84,0x45,0x87,0xD1,0x83); br(0xF0,'Q'); b(0xE6,0x86); br(0xD0,'Q'); b(0xC6,0x86)
    lab['Q']=len(code); b(0xC8); br(0xD0,'Z'); b(0xE6,0x84,0xA5,0x84,0xC9,0x80); br(0xD0,'Z'); b(0x60)
    for p,l in fix:
        d=lab[l]-p-1; assert -128<=d<128; code[p]=d&255
    while len(code)%4: code.append(0)
    return code

def total(data):
    return sum(data) & 0xFFFF


def program(machine, image):
    at, slots = SLOTS[machine]

    def rom(slot):
        i = BASE + at + slots.index(slot) * 0x4000
        return image[i:i + 0x4000]
    if machine == "atom":
        CODE, SUM = atom_code(), total(rom(4))
        return ['NEW']+[f'!#{0x2C00+i:X}=#'+CODE[i:i+4][::-1].hex().upper() for i in range(0,len(CODE),4)]+[
        '5A=0;FORI=0TO%d;A=A+I?#2C00;NEXT'%(len(CODE)-1), f'6IFA<>{sum(CODE)}THENPRINT"BAD CODE";END',
        '10E=0;R=0;PRINT$12;FORI=1TO200','20?#87=I*85;LINK#2C00',f'30IF(!#81&#FFFF)<>{SUM}THENE=E+1',
        '''40R=R+?#86;PRINT$30"PASS"I" ROM"E" RAM"R\'''','50NEXT', '60PRINT"DONE"', '70END','RUN']
    if machine == "electron":                                     # no ROM paging: BASIC is in; OS 0, or 1 in turbo mode
        paging, top, mode = "", "60", "6"
        checks = [("BASIC", "F%", "&80", "&C0", (total(rom(10)),), ""),
                  ("OS", "O%", "&C0", "&FC", (total(rom(0)[:0x3C00]), total(rom(1)[:0x3C00])), "")]
    else:                                                         # the Master swaps C000-DFFF for the filing system's RAM
        paging, top, mode = "SEI:LDA&F4:PHA:LDA&70:STA&F4:STA&FE30:", "7C", "7"
        start = 0x2000 if machine == "master" else 0
        checks = [("ROME", "E%", "&80", "&C0", (total(rom(14)),), "?&70=14:"), ("ROMF", "F%", "&80", "&C0", (total(rom(15)),), "?&70=15:"),
                  ("OS", "O%", f"&{0xC0 + start // 256:X}", "&FC", (total(rom(4)[start:0x3C00]),), "")]
    end = "PLA:STA&F4:STA&FE30:CLI:RTS" if paging else "RTS"
    lines = ["NEW", "MODE" + mode, "5HIMEM=&3000",                # in the program: typed on its own it didn't last on the Master
             f"10DIM C%200:FORP=0TO2STEP2:P%=C%:[OPTP:{paging}LDA#0:STA&71:STA&72:STA&73:TAY",
             f"20.L LDA(&73),Y:CLC:ADC&71:STA&71:BCCN:INC&72:.N INY:BNEL:INC&74:LDA&74:CMP&75:BNEL:{end}",
             f"30.W LDA#0:STA&73:STA&76:TAY:LDA#&30:STA&74:.X TYA:EOR&74:EOR&77:STA(&73),Y:INY:BNEX:INC&74:LDA&74:CMP#&{top}:BNEX:RTS",
             f"40.V LDA#0:STA&73:TAY:LDA#&30:STA&74:.Z TYA:EOR&74:EOR&77:CMP(&73),Y:BEQQ:INC&76:BNEQ:DEC&76:.Q INY:BNEZ:INC&74:LDA&74:CMP#&{top}:BNEZ:RTS:]NEXT",
             "50" + "".join(c[1] + "=0:" for c in checks) + "R%=0:FORI%=1TO200:?&77=I%*85"]
    for n, (_, var, a, b, sums, pre) in enumerate(checks):
        lines.append(f"{60 + n}{pre}?&74={a}:?&75={b}:CALLC%:S%=!&71 AND&FFFF:IF" + "AND".join(f"S%<>{s}" for s in sums) + f"THEN{var}={var}+1")
    return lines + ['90CALLW:CALLV:R%=R%+?&76:PRINTTAB(0,10);"PASS ";I%;' + "".join(f'" {c[0]} ";{c[1]};' for c in checks)
                    + '" RAM ";R%;"  ":NEXT:PRINT"DONE":END', "CLS", "RUN"]


class Telnet:
    def __init__(self):
        self.s = socket.create_connection(("multicore-1.local", 23), 8)
        self.s.settimeout(.004)
        time.sleep(.5)
        self.ask("quiet")
        time.sleep(.4)

    def ask(self, command, replies=1, limit=4):
        try:
            while self.s.recv(4096):
                pass
        except socket.timeout:
            pass
        self.s.sendall(command.encode() + b"\r\n")
        got, end = b"", time.time() + limit
        while time.time() < end:
            try:
                d = self.s.recv(4096)
                if not d:
                    break
                got += d
            except socket.timeout:
                pass
            if got.replace(b"\r", b"").count(b"\n> ") >= replies or replies > 1 and len(re.findall(rb"OK|ERR", got)) >= replies:
                break
        return got.decode("latin-1")

    def keys(self, commands, machine):
        """Grouped keys get lost on the Electron and the Atom (launcher/acorn/pico.py)."""
        for group in P.batches(commands) if machine in ("beeb", "master") else [[c] for c in commands]:
            if self.ask("\r\n".join(group), len(group)).count("OK") != len(group):
                sys.exit("the Pico didn't take a key: start again")
            if machine not in ("beeb", "master"):
                time.sleep(.04 if machine == "electron" else .09)      # the Atom lost keys with .025 (2026-12-24)


def main():
    args = [a for a in sys.argv[1:] if a != "--show"]
    machine = args[0]
    with open(args[1] if len(args) > 1 else os.path.join(ROOT, "fpga", "out", "sdram-fix", "flash.bin"), "rb") as f:
        lines = program(machine, f.read())
    if "--show" in sys.argv:
        print("\n".join(lines))
        return
    t = Telnet()
    said = t.ask("name") + t.ask("machine")
    if "name: Multicore-1" not in said:
        sys.exit("not Multicore-1: " + said)
    if f"running: {machine}" not in said:
        t.ask("machine " + machine)
        time.sleep(14)
        t = Telnet()
        said = t.ask("name") + t.ask("machine")
        if "name: Multicore-1" not in said or f"running: {machine}" not in said:
            sys.exit("the machine didn't start: " + said)
    ctrl = [] if machine == "atom" else [P.CTRL]
    t.keys([f"key {k:02x} tap" for k in (P.CAPS, P.SHIFT, P.CTRL)] + [f"key {k:02x} down" for k in ctrl] + [f"key {P.BREAK:02x} tap"], machine)
    time.sleep(.2)
    t.keys([f"key {k:02x} up" for k in ctrl], machine)
    time.sleep(5)
    for line in lines:
        t.keys(P.key_commands(line, machine), machine)
        time.sleep(.6 if machine == "atom" else .3)
    t.ask("key release")
    print("started: every number after PASS must stay 0, until DONE")


if __name__ == "__main__":
    main()
