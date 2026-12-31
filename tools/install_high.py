#!/usr/bin/env python3
"""Make a UF2 file that puts a firmware above 0xad000, where the bootloader can not write.

install_high.py goblit_right_with_dongle.uf2 out.uf2 [--first]

The board returns to the bootloader by itself. Then copy goblit_right_solo.uf2, which replaces the
installer. The report at 0xa2000 in CURRENT.UF2 is "ENOD", the number of wrong words (0) and the
crc32 of the firmware.

--first also erases the storage of the firmware. Do not use it for an update: the dongle would still
have the old pairing.
"""
import struct
import sys
import zlib

# install_high.c
PROGRAM = bytes.fromhex(
    "000004203d600200024ad2f80034002bfbd0704700e0014010b5074c0123c4f80435fff7f1ff0160fff7eeff"
    "0023c4f80435bde81040e7e700e001404ff41c3380b51c6858689e6872b6b4f52d2f05d3b0f56c2f02d8a319"
    "834244d94ff0ff3116e0c5f80475fff7cfffc5f80815fff7cbffc5f80485fff7c7ff01f580518142efd30025"
    "b54234d300231946b34238d320480223c0f804354ff42224fff7b4ffc0f80845fff7b0ff0023c0f804351a48"
    "fff7aafffff7b0ff4ff41c330430d968fff7aaff15492046fff7a6ff4ff080435722c3f81c25bff34f8f4ff0"
    "e023104ac3f80c2dfee70b4d214602274ff00008c5e705f5403328191968fff78dff0435c0e703f540321859"
    "12680433904218bf0131bbe700e0014004200a00454e4f440400fa05"
)
START, JOB, STAGE, REPORT = 0x26000, 0x27000, 0x30000, 0xA2000
TARGET, STORAGE, END = 0xAD000, 0xE4000, 0xEC000
FAMILY = 0xADA52840

source, output = sys.argv[1:3]
data = open(source, "rb").read()
firmware = bytearray()
for i in range(0, len(data), 512):
    address, length = struct.unpack_from("<II", data, i + 12)
    if address != TARGET + len(firmware):
        sys.exit("The firmware does not start at 0xad000 or has gaps")
    firmware += data[i + 32 : i + 32 + length]
if TARGET + len(firmware) > STORAGE or STAGE + len(firmware) > REPORT:
    sys.exit("The firmware is too large")

job = struct.pack(
    "<IIII", TARGET, END if "--first" in sys.argv else STORAGE, len(firmware), zlib.crc32(firmware)
)
blocks = []
for start, content in ((START, PROGRAM), (JOB, job), (STAGE, bytes(firmware))):
    for at in range(0, len(content), 256):
        blocks.append((start + at, content[at : at + 256].ljust(256, b"\xff")))

with open(output, "wb") as out:
    for number, (address, content) in enumerate(blocks):
        header = struct.pack(
            "<8I", 0x0A324655, 0x9E5D5157, 0x2000, address, 256, number, len(blocks), FAMILY
        )
        out.write((header + content).ljust(508, b"\0") + struct.pack("<I", 0x0AB16F30))
