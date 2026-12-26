# Read-only flash dump over a running esptool stub. 1 KB reads; on a failure
# the port is reopened (a failed transfer breaks the reads after it) and the
# block is read again in smaller pieces (256 B, then 64 B).
#
# Usage: dump_flash.py PORT OUT.bin [START [END]]
#   START/END default to 0 and the detected flash size. An existing OUT.bin
#   is updated in place, so a stopped dump can be resumed from START.
# Nothing is ever written to the device.
import os, sys, time
from esptool.cmds import detect_chip

if len(sys.argv) < 3:
    raise SystemExit(__doc__ or "usage: dump_flash.py PORT OUT.bin [START [END]]")

port, out = sys.argv[1], sys.argv[2]
start = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0
end_arg = int(sys.argv[4], 0) if len(sys.argv) > 4 else None
stats = {"fails": 0, "split": 0}
esp = None

def reconnect():
    global esp
    if esp is not None:
        try:
            esp._port.close()
        except Exception:
            pass
    time.sleep(2)
    esp = detect_chip(port, 115200, "no-reset").run_stub()

def flash_size():
    # JEDEC ID: manufacturer, memory type, capacity code (size = 2^code bytes).
    flash_id = esp.flash_id()
    code = (flash_id >> 16) & 0xFF
    print(f"flash id {flash_id:#08x} (manufacturer {flash_id & 0xFF:#04x}, "
          f"device {(flash_id >> 8) & 0xFF:#04x}{code:02x})", flush=True)
    return 1 << code if 0x12 <= code <= 0x1A else None

def read(off, size):
    try:
        d = esp.read_flash(off, size)
        if len(d) == size:
            return d
    except Exception:
        pass
    stats["fails"] += 1
    reconnect()
    return None

def read_range(off, size, piece):
    out_ = b""
    for sub in range(off, off + size, piece):
        d = read(sub, piece)
        if d is None:
            if piece <= 64:
                d = read(sub, piece)
                if d is None:
                    raise SystemExit(f"GIVE UP at {sub:#x} (resume: dump_flash.py {port} {out} {sub & ~0xFFF:#x})")
            else:
                stats["split"] += 1
                d = read_range(sub, piece, piece // 4)
        out_ += d
    return out_

reconnect()
print(f"chip {esp.get_chip_description()}", flush=True)
detected = flash_size()
if detected is None and end_arg is None:
    raise SystemExit("flash size not detected; pass END explicitly")
if detected is not None:
    print(f"flash size {detected // 0x100000} MB", flush=True)
end = end_arg if end_arg is not None else detected
total = max(end, detected or 0)

mode = "r+b" if os.path.exists(out) else "wb"
with open(out, mode) as f:
    if mode == "wb":
        f.truncate(total)
    t0 = time.time()
    for off in range(start, end, 0x1000):
        f.seek(off)
        f.write(read_range(off, 0x1000, 0x400))
        if (off + 0x1000) % 0x100000 == 0:
            print(f"{off + 0x1000:#x} done, fails={stats['fails']}, split={stats['split']}, {time.time()-t0:.0f}s",
                  flush=True)
print(f"complete {start:#x}-{end:#x}, fails={stats['fails']}, split={stats['split']}", flush=True)
