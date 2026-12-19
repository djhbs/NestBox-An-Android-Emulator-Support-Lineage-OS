"""Point libvine_helper.so's default guest DNS at 223.5.5.5,119.29.29.29.

The helper hardcodes "8.8.8.8" (three ADRP+ADD references). The rodata section
is packed, so space for the longer "223.5.5.5,119.29.29.29" string is reclaimed
by shortening the 142-byte ROM_INTEGRATION error message (same 0x21000 page as
the DNS references) and the three DNS references are retargeted to the new
string. No section sizes or offsets change.
"""
import struct
import sys

PATH = sys.argv[1] if len(sys.argv) > 1 else r"tools\nestbox\apk-decoded\lib\arm64-v8a\libvine_helper.so"

NEW_DNS = b"223.5.5.5\x00"
NEW_DNS2 = b"119.29.29.29\x00"
SHORT_MSG = b" unpatched init loads SELinux policy into phone kernel; refused. See ROM_INTEGRATION.md\x00"
MSG_OFF = 0x2175D
MSG_LEN = 142 + 1
NEW_OFF = MSG_OFF + len(SHORT_MSG)
NEW_OFF2 = NEW_OFF + len(NEW_DNS)

REFS = [(0x8D93C, 0x8D940, NEW_OFF), (0x909C0, 0x909C4, NEW_OFF), (0xD20FC, 0xD2100, NEW_OFF),
        (0xA370C, 0xA3710, NEW_OFF2), (0xD2108, 0xD210C, NEW_OFF2)]


def adrp(page, va, rd):
    imm = (page - (va & ~0xFFF)) >> 12
    assert -(1 << 20) <= imm < (1 << 20)
    imm &= 0x1FFFFF
    return 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | rd


def add(imm12, rd, rn):
    assert 0 <= imm12 < 4096
    return 0x91000000 | (imm12 << 10) | (rn << 5) | rd


def main():
    blob = bytearray(open(PATH, "rb").read())
    assert blob[MSG_OFF : MSG_OFF + 5] == b" not ", "unexpected message"
    assert len(SHORT_MSG) + len(NEW_DNS) + len(NEW_DNS2) <= MSG_LEN, "not enough space"
    blob[MSG_OFF : MSG_OFF + MSG_LEN] = SHORT_MSG + NEW_DNS + NEW_DNS2 + b"\x00" * (MSG_LEN - len(SHORT_MSG) - len(NEW_DNS) - len(NEW_DNS2))
    for adrp_va, add_va, target in REFS:
        old = struct.unpack_from("<I", blob, adrp_va)[0]
        rd = old & 31
        struct.pack_into("<I", blob, adrp_va, adrp(target & ~0xFFF, adrp_va, rd))
        struct.pack_into("<I", blob, add_va, add(target & 0xFFF, rd, rd))
    open(PATH, "wb").write(blob)
    print("patched", PATH, "dns1 at", hex(NEW_OFF), "dns2 at", hex(NEW_OFF2))


if __name__ == "__main__":
    main()
