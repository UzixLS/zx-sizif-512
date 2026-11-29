"""Offline integration tests. Guest instructions exercise the unmodified RTL.

No internal state is injected. Generated ROMs, scripts and dumps live in out/tests.
--system adds the slower original-firmware boot/keyboard checks.
"""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import wave

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
OUT = HERE / "out/tests"


class Guest:
    def __init__(self, machine=3, turbo=0, joy=0, sd=0, unmap=True):
        self.code = bytearray(b"\xeb\xeb\xf3\x31\xff\xbf")
        for reg, value in ((2, machine), (3, turbo), (7, joy), (9, sd), (0x12, 1)):
            self.out((reg << 8) | 255, value)
        # Read F000 to leave Magic through its normal external bus protocol.
        if unmap:
            self.emit(0x3A, 0, 0xF0)

    def emit(self, *values):
        self.code.extend(values)
        return self

    def word(self, value):
        self.code.extend(struct.pack("<H", value))
        return self

    def out(self, port, value):
        return (
            self.emit(0x01)
            .word(port)  # LD BC,port
            .emit(0x3E, value, 0xED, 0x79)  # LD A,value; OUT (C),A
        )

    def store(self, address, value):
        return self.emit(0x3E, value, 0x32).word(address)

    def read(self, address, dest):
        # LD A,(address); LD (dest),A
        return self.emit(0x3A).word(address).emit(0x32).word(dest)

    def inp(self, port, dest):
        return (
            self.emit(0x01)
            .word(port)  # LD BC,port
            .emit(0xED, 0x78, 0x32)
            .word(dest)  # IN A,(C); LD (dest),A
        )

    def loop(self, address=None):
        if address is None:
            address = len(self.code)
        return self.emit(0xC3).word(address)

    def image(self, size=524288):
        assert len(self.code) < 0x3F00
        return (self.code + bytes([0xFF]) * (16384 - len(self.code))) * (size // 16384)


def build_checks():
    help_result = subprocess.run([str(EXE), "--help"], capture_output=True, text=True, check=True)
    if "--trace FILE.vcd" in help_result.stdout:
        guest = Guest().loop()
        reference, _ = run("vcd-reference", guest, frames=3)
        trace = OUT / "window.vcd"
        traced, _ = run(
            "vcd-window",
            guest,
            frames=3,
            args=("--trace", str(trace), "--trace-start", "1", "--trace-frames", "1"),
        )
        assert traced == reference
        assert (OUT / "vcd-window.ppm").read_bytes() == (OUT / "vcd-reference.ppm").read_bytes()
        contents = trace.read_text()
        assert "$enddefinitions" in contents and "$var" in contents
        timestamps = [int(value) for value in re.findall(r"^#(\d+)$", contents, re.M)]
        assert timestamps and timestamps == sorted(timestamps)
        assert 20_000_000_000 <= timestamps[0] < timestamps[-1] < 42_000_000_000
    else:
        for option, value in (
            ("--trace", "unused.vcd"),
            ("--trace-start", "0"),
            ("--trace-frames", "1"),
        ):
            result = subprocess.run([str(EXE), option, value], capture_output=True, text=True)
            assert result.returncode == 1 and "make build-vcd" in result.stderr, result

    # Relocate a binary into a miniature project. Both build directory layouts
    # must find the same ROM and Flash state independently of the working directory.
    project = OUT / "build-layout"
    sim_root = project / "cpld/sim"
    binary = sim_root / "obj_dir" / EXE.parent.name / EXE.name
    binary.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(EXE, binary)
    rom = project / "rom/sizif512-040.rom"
    rom.parent.mkdir(parents=True, exist_ok=True)
    image = Guest().store(0x8176, 0x36).loop().image()
    rom.write_bytes(image)
    source_hash = 14695981039346656037
    for value in image:
        source_hash = ((source_hash ^ value) * 1099511628211) & ((1 << 64) - 1)
    state = sim_root / "out/flash" / f"sizif512-{source_hash:x}.flash"
    state.parent.mkdir(parents=True, exist_ok=True)
    state.write_bytes(b"invalid state for path-discovery test")
    command = [str(binary), "--headless", "--unlimited", "--frames", "1"]
    result = subprocess.run(command, cwd=OUT, capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and "Flash state does not match ROM" in result.stderr, result
    result = subprocess.run(
        command + ["--no-flash-state"], cwd=OUT, capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0 and "frames=1 " in result.stdout, result
    print("PASS: build trace capability, ROM discovery and shared Flash location", flush=True)


def run(name, guest=None, frames=5, args=(), keys=None, expected=0):
    prefix = OUT / name
    cmd = [
        str(EXE),
        "--headless",
        "--unlimited",
        "--frames",
        str(frames),
        "--dump-ram",
        str(prefix.with_suffix(".ram")),
        "--screenshot",
        str(prefix.with_suffix(".ppm")),
        "--timing-report",
        str(prefix.with_suffix(".json")),
    ]
    if "--flash-state" not in args:
        cmd.append("--no-flash-state")
    if guest:
        rom = prefix.with_suffix(".rom")
        rom.write_bytes(guest.image())
        cmd += ["--rom", str(rom)]
    if keys:
        script = prefix.with_suffix(".keys")
        script.write_text(keys)
        cmd += ["--keys", str(script)]
    cmd += list(args)
    result = subprocess.run(cmd, cwd=HERE, text=True, capture_output=True, timeout=900)
    prefix.with_suffix(".log").write_text(result.stdout + result.stderr)
    assert result.returncode == expected, (name, result.returncode, result.stdout, result.stderr)
    if expected:
        if expected == 2:
            assert json.loads(prefix.with_suffix(".json").read_text())["total"] > 0
        return None, result.stdout
    ram = prefix.with_suffix(".ram").read_bytes()
    assert len(ram) == 524288
    print("PASS", name, result.stdout.splitlines()[-1], flush=True)
    return ram, result.stdout


def fixed(ram, address):
    bank = 29 if address < 0x8000 else 26
    return ram[bank * 16384 + (address & 16383)]


def sd_controllers():
    for controller, control, data_port, select in ((1, 0xE7, 0xEB, 0), (2, 0x77, 0x57, 1)):
        for readonly in (False, True):
            card = OUT / f"spi-{controller}-{readonly}.img"
            with card.open("wb") as f:
                f.truncate(16 * 1024 * 1024)
            pattern = bytes((i ^ 0x5A) & 255 for i in range(512))
            with card.open("r+b") as f:
                f.seek(512)
                f.write(pattern)
            g = Guest(sd=controller)
            g.out(control, select)

            def crc7(values):
                crc = 0
                for b in values:
                    for bit in range(8):
                        crc <<= 1
                        if (b ^ crc) & 128:
                            crc ^= 9
                        b = (b << 1) & 255
                return ((crc << 1) | 1) & 255

            def cmd(index, argument=0):
                values = [64 | index, *argument.to_bytes(4, "big")]
                for b in values + [crc7(values)]:
                    g.out(data_port, b)

            def receive(dest, count):
                for i in range(count):
                    g.inp(data_port, dest + i)

            for i, (command, argument) in enumerate(
                ((0, 0), (8, 0x1AA), (55, 0), (41, 0x40000000))
            ):
                cmd(command, argument)
                receive(0x8100 + i * 16, 16)

            cmd(17, 512)
            receive(0x8400, 520)

            cmd(24, 512)
            receive(0x8140, 8)
            g.out(data_port, 0xFE)
            for b in range(512):
                g.out(data_port, (b ^ 0xA5) & 255)
            g.out(data_port, 255).out(data_port, 255)
            receive(0x8150, 16)
            g.store(0x81FF, 0xA5).loop()

            args = ["--sd-image", str(card)]
            if readonly:
                args.append("--sd-readonly")
            ram, text = run(f"spi-{controller}-{readonly}", g, frames=8, args=args)
            assert fixed(ram, 0x81FF) == 0xA5, "Guest did not finish SPI transaction"
            got = bytes(fixed(ram, 0x8400 + i) for i in range(520))
            assert pattern in got, (controller, readonly, got[:20].hex())
            with card.open("rb") as f:
                f.seek(512)
                saved = f.read(512)
            assert saved == (pattern if readonly else bytes((i ^ 0xA5) & 255 for i in range(512)))
            response = bytes(fixed(ram, 0x8150 + i) for i in range(16))
            assert (13 if readonly else 5) in response, (readonly, response.hex())


def audio_video():
    for port, high, channels in (
        (0xFE, 16, "both"),
        (0xFB, 128, "both"),
        (0xDF, 128, "both"),
        (0x0F, 128, "left"),
        (0x1F, 128, "left"),
        (0x4F, 128, "right"),
        (0x5F, 128, "right"),
    ):
        g = Guest()
        loop = len(g.code)
        for level in (high, 0):
            g.emit(0x3E, level, 0xD3, port, 0x06, 100, 0x10, 0xFE)
        g.loop(loop)
        wav = OUT / f"audio-{port}.wav"
        run(f"audio-{port}", g, frames=5, args=("--audio-wav", str(wav)))
        with wave.open(str(wav)) as f:
            assert f.getframerate() == 48000 and f.getnchannels() == 2 and f.getsampwidth() == 2
            samples = struct.unpack("<" + "h" * (f.getnframes() * 2), f.readframes(f.getnframes()))
        left = samples[::2][-2400:]
        right = samples[1::2][-2400:]
        left_amp = max(left) - min(left)
        right_amp = max(right) - min(right)
        if channels == "both":
            assert left == right
            assert (7500 < left_amp < 9500) if port == 0xFE else (15000 < left_amp < 19000), (
                port,
                left_amp,
            )
        elif channels == "left":
            assert 7500 < left_amp < 9500 and right_amp < 100
        else:
            assert 7500 < right_amp < 9500 and left_amp < 100
        channel = right if channels == "right" else left
        edges = sum(a <= 0 < b for a, b in zip(channel, channel[1:]))
        assert 64 <= edges <= 68, (port, edges)  # 3.5 MHz / 2650 T = 1320.75 Hz
    run("video-pattern", frames=3, args=("--test-pattern",))
    ppm = (OUT / "video-pattern.ppm").read_bytes().split(b"\n", 3)[3]
    assert len(ppm) == 352 * 288 * 3
    assert len(set(ppm[i : i + 3] for i in range(0, len(ppm), 3))) >= 15
    run("video-flash", frames=19, args=("--test-pattern",))
    flashed = (OUT / "video-flash.ppm").read_bytes().split(b"\n", 3)[3]
    regular = (60 * 352 + 52) * 3
    blink = (50 * 352 + 244) * 3
    assert ppm[regular : regular + 3] == flashed[regular : regular + 3]
    assert ppm[blink : blink + 3] != flashed[blink : blink + 3], "FLASH did not swap ink/paper"
    for shadow, expected in ((False, b"\x00\xcd\x00"), (True, b"\xcd\x00\x00")):
        g = Guest()
        g.out(0x7FFD, 5).store(0xC000, 255).store(0xD800, 4)
        g.out(0x7FFD, 7).store(0xC000, 255).store(0xD800, 2)
        g.out(0x7FFD, 8 if shadow else 0).loop()
        name = "shadow-" + str(shadow)
        run(name, g, frames=4)
        p = (OUT / (name + ".ppm")).read_bytes().split(b"\n", 3)[3]
        assert p[(48 * 352 + 52) * 3 : (48 * 352 + 53) * 3] == expected


def paging_interrupts():
    for mode, banks in (
        (1, [24, 25, 26, 27]),
        (3, [28, 29, 30, 31]),
        (5, [28, 29, 30, 27]),
        (7, [28, 31, 30, 27]),
    ):
        payload = Guest()
        payload.code.clear()
        payload.out(0x1FFD, mode)
        for slot in range(4):
            payload.store(slot * 16384 + 0x123, 0xB0 + slot)
        payload.loop(0xA000 + len(payload.code))
        g = Guest(machine=2)
        for page in (2, 6):
            (
                g.out(0x7FFD, page)
                .emit(0x21)
                .word(0x1000)  # LD HL,ROM payload
                .emit(0x11)
                .word(0xE000)  # LD DE,RAM destination
                .emit(0x01)
                .word(len(payload.code))  # LD BC,payload size
                .emit(0xED, 0xB0)  # LDIR
            )
        g.out(0x7FFD, 0).emit(0xC3).word(0xA000)
        g.code.extend(bytes(0x1000 - len(g.code)))
        g.code.extend(payload.code)
        ram, _ = run(f"plus3-allram-{mode}", g, frames=4)
        for slot, bank in enumerate(banks):
            assert ram[bank * 16384 + 0x123] == 0xB0 + slot, (mode, slot, bank)
    g = Guest(sd=1)
    for page in range(16):
        g.out(0xE3, 0x80 | page).store(0x2123, page + 1)
    g.out(0xE3, 0)
    for ext in range(4):
        g.out(0xDFFD, ext).out(0x7FFD, 0).store(0xC321, ext + 1)
    g.loop()
    ram, _ = run("divmmc-reserved", g)
    for page in range(16):
        assert ram[131072 + page * 8192 + 0x123] == page + 1
    assert ram[24 * 16384 + 0x321] == 3 and ram[16 * 16384 + 0x321] == 4

    g = Guest().store(0x8100, 0).emit(0xC3).word(0x100)
    assert len(g.code) <= 0x38
    g.code.extend(bytes(0x38 - len(g.code)))
    (
        g.emit(0xF5, 0x3A)
        .word(0x8100)  # PUSH AF; LD A,(interrupt counter)
        .emit(0x3C, 0x32)
        .word(0x8100)  # INC A; LD (interrupt counter),A
        .emit(0xF1, 0xFB, 0xED, 0x4D)  # POP AF; EI; RETI
    )
    g.code.extend(bytes(0x66 - len(g.code)))
    (
        g.emit(0xEB, 0xEB)  # Magic entry handshake
        .store(0xC200, 0x93)
        .emit(0x3A)
        .word(0xF000)  # Leave Magic through the external bus
        .emit(0xED, 0x45)  # RETN
    )
    g.code.extend(bytes(0x100 - len(g.code)))
    g.emit(0xED, 0x56, 0xFB, 0x76, 0xC3).word(0x103)
    ram, _ = run("int-nmi", g, frames=6, keys="2 MAGIC down\n4 MAGIC up\n")
    assert fixed(ram, 0x8100) >= 3 and ram[7 * 16384 + 0x200] == 0x93

    for kind, grades in (("nmos", (4, 6, 8)), ("cmos", (4, 6, 8, 10, 20))):
        for grade in grades:
            g = Guest(unmap=False).emit(0x01).word(0x12FF).emit(0xED, 0x71)
            g.inp(0x00FF, 0xC100).loop()
            ram, text = run(
                f"cpu-{kind}-{grade}",
                g,
                frames=3,
                args=("--cpu-type", kind, "--cpu-grade", str(grade)),
            )
            assert (ram[7 * 16384 + 0x100] & 16) == (16 if kind == "cmos" else 0)


def rom_sets():
    for size in (131072, 262144, 524288):
        for mode, expected in (("normal", 0), ("diag", 16), ("zxdiag", 24)):
            if size != 524288 and mode != "normal":
                continue
            g = Guest().read(0x3FFF, 0x8000).loop()
            raw = bytearray(g.image(size))
            for bank in range(size // 16384):
                raw[(bank + 1) * 16384 - 1] = bank
            g.image = lambda: raw
            ram, _ = run(f"rom-{size}-{mode}", g, frames=3, args=("--rom-set", mode))
            assert fixed(ram, 0x8000) == expected


def hardware_keys():
    for key, bit in (("F1", 2), ("F2", 4), ("F5", 1), ("JOY_START", 2), ("JOY_MODE", 1)):
        g = Guest(unmap=False)
        loop = len(g.code)
        g.inp(0xFF, 0xC100).loop(loop)
        keys = f"1 {key} down\n"
        ram, _ = run("hardware-" + key, g, frames=3, keys=keys, args=("--keyboard", "ps2"))
        assert ram[7 * 16384 + 0x100] & bit, key
        ram, _ = run(
            "hardware-release-" + key,
            g,
            frames=5,
            keys=keys + f"3 {key} up\n",
            args=("--keyboard", "ps2"),
        )
        assert not (ram[7 * 16384 + 0x100] & bit), key
    for key in ("F10", "F12"):
        g = (
            Guest(unmap=False)
            .emit(0x3A)
            .word(0xC110)  # LD A,(boot counter)
            .emit(0x3C, 0x32)
            .word(0xC110)  # INC A; LD (boot counter),A
            .loop()
        )
        ram, _ = run(
            "hardware-reset-" + key,
            g,
            frames=6,
            keys=f"2 {key} down\n3 {key} up\n",
            args=("--keyboard", "ps2"),
        )
        assert ram[7 * 16384 + 0x110] >= 2, key


def quick():
    g = Guest()
    for ext in range(4):
        g.out(0xDFFD, ext)
        for page in range(8):
            bank = (3 - ext) * 8 + page
            g.out(0x7FFD, page).store(0xC123, bank + 1).store(0xFFFE, bank ^ 0xA5)
    g.out(0xDFFD, 0)
    for page in range(8):
        g.out(0x7FFD, page).read(0xC123, 0x8100 + page)
    g.out(0x7FFD, 0x23).out(0x7FFD, 6).store(0xC124, 0x9D).loop()
    ram, text = run("paging-512", g)
    for bank in range(32):
        assert ram[bank * 16384 + 0x123] == bank + 1, (bank, ram[bank * 16384 + 0x123])
        assert ram[bank * 16384 + 0x3FFE] == bank ^ 0xA5
    assert bytes(fixed(ram, 0x8100 + i) for i in range(8)) == bytes(range(25, 33))
    assert ram[27 * 16384 + 0x124] == 0x9D and "paging=0x23" in text

    for machine in range(4):
        for turbo in range(5):
            g = Guest(machine, turbo).store(0x8000, 0x90 + machine * 5 + turbo).loop()
            ram, text = run(f"machine-{machine}-turbo-{turbo}", g, frames=3)
            assert fixed(ram, 0x8000) == 0x90 + machine * 5 + turbo
            assert f"machine={machine} turbo={turbo}" in text

    for backend in ("matrix", "ps2"):
        g = Guest()
        loop = len(g.code)
        g.inp(0xFDFE, 0x8100).inp(0xFEFE, 0x8101).inp(0x001F, 0x8102).loop(loop)
        keys = "1 A down\n1 JOY_UP down\n1 JOY_RIGHT down\n1 JOY_B down\n"
        ram, _ = run("input-" + backend, g, keys=keys, args=("--keyboard", backend))
        assert fixed(ram, 0x8100) & 31 == 30, (backend, fixed(ram, 0x8100))
        assert fixed(ram, 0x8101) & 31 == 31
        assert fixed(ram, 0x8102) & 31 == 25, fixed(ram, 0x8102)
        ram, _ = run(
            "release-" + backend,
            g,
            keys=keys + "3 A up\n3 JOY_UP up\n3 JOY_RIGHT up\n3 JOY_B up\n",
            args=("--keyboard", backend),
        )
        assert fixed(ram, 0x8100) & 31 == 31 and fixed(ram, 0x8102) == 0

    # ULAplus palette lives in the last 64 bytes of physical bank 7.
    g = Guest()
    for i in range(64):
        g.out(0xBF3B, i).out(0xFF3B, i * 3)
    g.store(0x4000, 255).store(0x5800, 1).out(0xBF3B, 64).out(0xFF3B, 1).loop()
    ram, _ = run("ulaplus", g)
    assert ram[8 * 16384 - 64 : 8 * 16384] == bytes(i * 3 for i in range(64))
    ppm = (OUT / "ulaplus.ppm").read_bytes().split(b"\n", 3)[3]
    pixel = lambda x, y: ppm[(y * 352 + x) * 3 : (y * 352 + x + 1) * 3]
    assert pixel(52, 48) == bytes((0, 0, 255)), pixel(52, 48)
    assert pixel(10, 10) == bytes((218, 0, 0)), pixel(10, 10)

    for grade in (55, 70, 85, 100, 120, 150, 200):
        run(
            f"grade-{grade}",
            Guest().loop(),
            frames=3,
            args=("--sram-grade", str(grade), "--flash-grade", str(grade)),
        )
        report = json.loads((OUT / f"grade-{grade}.json").read_text())
        assert ("synthetic" in report["profiles"]["sram"]) == (grade > 70)
        if grade >= 85:
            assert report["total"] > 0
    run(
        "strict",
        Guest().loop(),
        frames=3,
        args=("--sram-grade", "200", "--timing-check", "error"),
        expected=2,
    )
    sd_controllers()
    audio_video()
    paging_interrupts()
    rom_sets()
    hardware_keys()

    g = Guest(joy=1)
    loop = len(g.code)
    g.inp(0xEFFE, 0x8100).inp(0x7FFE, 0x8101).loop(loop)
    keys = "".join(f"1 JOY_{key} down\n" for key in ("UP", "RIGHT", "A", "B", "C"))
    ram, _ = run("sinclair", g, keys=keys)
    assert fixed(ram, 0x8100) & 31 == 20 and fixed(ram, 0x8101) & 31 == 19
    buttons = ("UP", "DOWN", "LEFT", "RIGHT", "A", "B", "C", "X", "Y", "Z", "START", "MODE")
    keys = "".join(f"1 JOY_{key} down\n" for key in buttons)
    _, text = run("sega-all-buttons", Guest().loop(), keys=keys)
    assert " joy=4095 " in text


def system():
    # Select 48 BASIC from the original Pentagon menu, enter PRINT 2+2.
    script = []
    for frame, key in (
        (100, "DOWN"),
        (112, "DOWN"),
        (124, "DOWN"),
        (136, "ENTER"),
        (280, "P"),
        (292, "2"),
        (304, "PLUS"),
        (316, "2"),
        (328, "ENTER"),
    ):
        script += [f"{frame} {key} down", f"{frame+4} {key} up"]
    for backend in ("matrix", "ps2"):
        ram, _ = run(
            "basic-" + backend, frames=350, args=("--keyboard", backend), keys="\n".join(script)
        )
        # The first character on screen is ROM glyph '4' (physical bank 29).
        rom = (REPO_ROOT / "rom/sizif512-040.rom").read_bytes()
        glyph = rom[0x4000 + 0x3C00 + ord("4") * 8 : 0x4000 + 0x3C00 + ord("4") * 8 + 8]
        observed = bytes(ram[29 * 16384 + y * 256] for y in range(8))
        assert observed == glyph, (backend, observed.hex(), glyph.hex())
    run("nmos-boot", frames=150, args=("--cpu-type", "nmos", "--cpu-grade", "4"))
    assert "cmos=0" in (OUT / "nmos-boot.log").read_text()


def magic_persistence(backend):
    state = OUT / f"magic-{backend}.flash"
    state.unlink(missing_ok=True)
    events = ["100 MAGIC down", "150 MAGIC up"]

    def key(frame, name):
        events.extend((f"{frame} {name} down", f"{frame+3} {name} up"))

    key(160, "RIGHT")
    for i in range(8):
        key(172 + i * 8, "DOWN")
    key(236, "ENTER")
    for i in range(5):
        key(248 + i * 8, "DOWN")
    key(288, "ENTER")
    run(
        "magic-save-" + backend,
        frames=320,
        keys="\n".join(events),
        args=("--keyboard", backend, "--flash-state", str(state)),
    )
    assert state.exists(), "Magic did not save Flash"
    raw = state.read_bytes()
    assert len(raw) == 524288 + 24 and raw[24 + 0xA004 + 3] == 1, "Saved CPU clock is not 4.4 MHz"
    _, text = run("magic-reload-" + backend, frames=100, args=("--flash-state", str(state)))
    assert "turbo=1" in text, "Magic did not reload the saved clock"


def fat16_root_file(image, name):
    with Path(image).open("rb") as f:
        mbr = f.read(512)
        start = struct.unpack_from("<I", mbr, 454)[0]
        f.seek(start * 512)
        boot = f.read(512)
        spc = boot[13]
        reserved = struct.unpack_from("<H", boot, 14)[0]
        fats = boot[16]
        entries = struct.unpack_from("<H", boot, 17)[0]
        fatsz = struct.unpack_from("<H", boot, 22)[0]
        root = start + reserved + fats * fatsz
        data = root + (entries * 32 + 511) // 512
        stem, ext = name.split(".")
        target = (stem.ljust(8) + ext.ljust(3)).encode()
        f.seek(root * 512)
        directory = f.read(entries * 32)
        for i in range(0, len(directory), 32):
            entry = directory[i : i + 32]
            if entry[:11] != target:
                continue
            cluster = struct.unpack_from("<H", entry, 26)[0]
            size = struct.unpack_from("<I", entry, 28)[0]
            result = bytearray()
            while 2 <= cluster < 0xFFF8 and len(result) < size:
                f.seek((data + (cluster - 2) * spc) * 512)
                result += f.read(spc * 512)
                f.seek((start + reserved) * 512 + cluster * 2)
                cluster = struct.unpack("<H", f.read(2))[0]
            return bytes(result[:size])
    raise AssertionError("FAT file not found: " + name)


def dos_test(archive):
    from prepare_sd import make_image

    card = OUT / "esxdos089.img"
    card.unlink(missing_ok=True)
    make_image(archive, card)
    events = []

    def key(frame, name):
        events.extend((f"{frame} {name} down", f"{frame+2} {name} up"))

    for frame, name in ((260, "DOWN"), (272, "DOWN"), (284, "DOWN"), (296, "ENTER")):
        key(frame, name)
    for i, ch in enumerate(".CP SIMTEST.TXT RESULT.TXT\n"):
        key(420 + i * 5, {".": "PERIOD", " ": "SPACE", "\n": "ENTER"}.get(ch, ch))
    _, text = run("dos-copy", frames=800, keys="\n".join(events), args=("--sd-image", str(card)))
    assert fat16_root_file(card, "RESULT.TXT") == b"Sizif-512 SD read/write test\r\n"
    assert re.search(r"sd_writes=[1-9]", text)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default="obj_dir/release-lto1/Vsizif")
    parser.add_argument(
        "--build-checks", action="store_true", help="check build-specific CLI and paths"
    )
    parser.add_argument("--system", action="store_true")
    parser.add_argument(
        "--dos-zip", type=Path, help="run the esxDOS filesystem test using a local 0.8.9 ZIP"
    )
    parser.add_argument("--magic", choices=("matrix", "ps2"), help="run the Magic persistence test")
    args = parser.parse_args()
    EXE = (HERE / args.exe).resolve()
    if os.name == "nt" and EXE.suffix != ".exe":
        EXE = EXE.with_suffix(".exe")
    OUT.mkdir(parents=True, exist_ok=True)
    if args.build_checks:
        build_checks()
    elif args.dos_zip:
        dos_test(args.dos_zip)
    elif args.magic:
        magic_persistence(args.magic)
    elif args.system:
        system()
    else:
        quick()
        build_checks()
