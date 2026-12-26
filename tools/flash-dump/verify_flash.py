# Compare a dump with the chip's own FLASH_MD5SUM, 1 MB at a time.
# Usage: verify_flash.py PORT DUMP.bin   (the dump length sets the range)
import hashlib, sys
from esptool.cmds import detect_chip

if len(sys.argv) < 3:
    raise SystemExit("usage: verify_flash.py PORT DUMP.bin")

esp = detect_chip(sys.argv[1], 115200, "no-reset").run_stub()
print(f"chip {esp.get_chip_description()}", flush=True)
data = open(sys.argv[2], "rb").read()
if len(data) == 0 or len(data) % 0x100000:
    raise SystemExit(f"dump size {len(data):#x} is not a whole number of MB")
bad = []
for off in range(0, len(data), 0x100000):
    chip = esp.flash_md5sum(off, 0x100000)
    chip = chip.hex() if isinstance(chip, (bytes, bytearray)) else chip
    local = hashlib.md5(data[off:off + 0x100000]).hexdigest()
    ok = chip.lower() == local
    if not ok: bad.append(off)
    print(f"{off:#09x} {'OK ' if ok else 'BAD'} chip={chip} file={local}", flush=True)
print("ALL OK" if not bad else f"MISMATCH at {[hex(b) for b in bad]}")
print("sha256 =", hashlib.sha256(data).hexdigest())
