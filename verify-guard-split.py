"""Execute the packaged guard unchanged at EL1 against an EL3 SMC test double."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("candidate", type=Path)
parser.add_argument("--case")
args = parser.parse_args()
root = Path(__file__).resolve().parent
_capture_env = os.environ.get("NT01_CAPTURE_DIR")
if _capture_env:
    _capture_dir = Path(_capture_env)
elif (root.parent / "vendor" / "capture-nt01-1.0.31").exists():
    _capture_dir = (root.parent / "vendor" / "capture-nt01-1.0.31").resolve()
else:
    _capture_dir = root.parents[2] / "diagnostics/live-nt01-1.0.31"
manifest = json.loads(args.candidate.with_name("guard-manifest.json").read_text())
raw = args.candidate.read_bytes()
digest = lambda data: hashlib.sha256(data).hexdigest()
assert digest(raw) == manifest["artifact_sha256"]
offset = 4096 + int(manifest["guard_rva"], 0)
code = raw[offset : offset + manifest["guard_bytes"]]
assert digest(code) == manifest["guard_sha256"]
assert (manifest["constants"]["WDT_BARK_MS"], manifest["constants"]["WDT_BITE_MS"]) == (30000, 45000)

# Input x0/x1/x2, returned x0/x1/x2. x2 in STATUS is elapsed time, not a deadline.
def status(raw_control, rc=0, elapsed=19453):
    return (0x86000006, 0, 0, rc, raw_control, elapsed)

def call(low, x1=0, x2=0, rc=0):
    return (0x86000000 + low, x1, x2, rc, 0xabcd, 0x1234)

# The packaged instruction offsets are asserted at EL3 using the exception PC.
sites = [off for off in range(0, len(code)-3, 4) if code[off:off+4] == bytes.fromhex("030000d4")]
assert len(sites) == 7
active_sites = [sites[i] for i in (0, 4, 5, 6)]
inactive_sites = [sites[i] for i in (0, 1, 2, 3, 5, 6)]
all_sites = set(active_sites + inactive_sites)
assert all_sites == {off for off in range(0,len(code)-3,4) if code[off:off+4] == bytes.fromhex("030000d4")}
active = [status(1), call(8, 30000, 45000), call(7), status(1, elapsed=13)]
inactive = [status(0), call(8, 30000, 0xffff), call(8, 0xffff, 45000), call(5, 3), call(7), status(1, elapsed=99)]
cases = {"active-ok": (active, True), "inactive-ok": (inactive, True),
         "active-opaque-bits": ([status(0x20003)] + active[1:], True),
         "inactive-opaque-bits": ([status(0x40002)] + inactive[1:], True),
         "status-rejected": ([status(0, rc=0xffffffff)], False),
         "inactive-expired": ([status(0x80000000)], False),
         "active-expired": ([status(0x80000001)], False)}
for path, seq in (("active", active), ("inactive", inactive)):
    for index in range(1, len(seq)):
        failing = list(seq[index])
        failing[3] = 0xfffffffc
        cases[f"{path}-reject-call-{index+1}"] = (seq[:index] + [tuple(failing)], False)
    for raw_status in (0, 0x80000000, 0x80000001):
        cases[f"{path}-final-{raw_status:08x}"] = (seq[:-1] + [status(raw_status)], False)

bootstrap = """
    adr x9, Vectors
    msr vbar_el3, x9
    mov x9, #0x431
    msr scr_el3, x9
    mov x9, #0x3c5
    msr spsr_el3, x9
    adr x9, TestEl1
    msr elr_el3, x9
    isb
    eret
TestEl1:
"""
monitor = """
.balign 2048
Vectors:
    .rept 8
    b Unexpected
    .space 124
    .endr
    b LowerSync
    .space 124
    .rept 7
    b Unexpected
    .space 124
    .endr
LowerSync:
    mrs x9, esr_el3
    lsr x9, x9, #26
    cmp x9, #0x17
    b.ne Unexpected
    LoadFull x9, CHECKPOINT_BASE
    ldr w10, [x9, #0x2ec]
    cmp w10, #EXPECTED_COUNT
    b.hs Unexpected
    adr x11, Responses
    mov x12, #56
    madd x11, x10, x12, x11
    mrs x15, elr_el3
    LoadFull x16, (START_IMAGE + GUARD_RVA + 4)
    sub x15, x15, x16
    ldr x16, [x11, #48]
    cmp x15, x16
    b.ne Unexpected
    ldp x12, x13, [x11]
    ldr x14, [x11, #16]
    cmp x0, x12
    b.ne Unexpected
    cmp x1, x13
    b.ne Unexpected
    cmp x2, x14
    b.ne Unexpected
    add w10, w10, #1
    str w10, [x9, #0x2ec]
    ldr x0, [x11, #24]
    ldp x1, x2, [x11, #32]
    eret
Unexpected:
    LoadFull x0, 0x20
    adr x1, MonitorFailure
    hlt #0xf000
MonitorFailure:
    .quad 0x20026, 73
Responses:
"""
class SecureMachine:
    @staticmethod
    def run(argv, **kwargs):
        if argv[0] == "qemu-system-aarch64":
            argv = list(argv)
            argv[argv.index("virt,virtualization=off")] += ",secure=on"
        return subprocess.run(argv, **kwargs)

api = runpy.run_path(str(root / "board/tests/test-nt01-mu-entry.py"))
fixture = api["run_case"]
fixture.__globals__["subprocess"] = SecureMachine
adt = _capture_dir / "active.dtb"

with tempfile.TemporaryDirectory(prefix="nt01-a-guard-el3-") as td:
    temp = Path(td)
    build = runpy.run_path(str(root / "board/scripts/build-mu-entry.py"))
    binary_dir = temp / "build"
    binary_dir.mkdir()
    rebuilt = build["compile_guard"](binary_dir, manifest["constants"])
    assert rebuilt == code, "rebuilt guard differs from the packaged bytes"
    disasm = subprocess.check_output(["llvm-objdump-20", "-d", str(binary_dir / "guard.elf")], text=True)
    evidence = args.candidate.resolve().parents[1] / "evidence"
    evidence.mkdir(exist_ok=True)
    (evidence / "guard.disasm.txt").write_text(disasm)
    for name, (sequence, allow) in cases.items():
        if args.case and args.case != name:
            continue
        def compile_fixture(folder, source, constants, output):
            constants.update(SHOULD_ALLOW=int(allow), EXPECTED_COUNT=len(sequence))
            fail = "Fail" if output.name == "fake.fd" else "StockFail"
            check = ("LoadFull x9, CHECKPOINT_BASE\n    ldr w10, [x9, #0x2ec]\n"
                     f"    cmp w10, #EXPECTED_COUNT\n    b.ne {fail}\n")
            if output.name == "fake.fd":
                source = source.replace(".if CHECKPOINT_MU", check + ".if CHECKPOINT_MU", 1)
                if not allow:
                    source = source.replace(".text\n", ".text\n b Fail\n", 1)
            else:
                sites = active_sites if name.startswith("active") else inactive_sites
                rows = "\n".join("    .quad " + ", ".join(map(hex, (*reply, pc)))
                                 for reply, pc in zip(sequence, sites))
                source = source.replace(".text\n", ".text\n" + bootstrap, 1)
                source = source.replace(".org STOCK_RVA", monitor + rows + "\n.org STOCK_RVA", 1)
                source = source.replace("StockContinuation:\n", "StockContinuation:\n" + check, 1)
                source = source.replace("LoadFull x11, 0x4e543033", "LoadFull x11, 0", 1)
            api["compile_image"](folder, source, constants, output)
        fixture.__globals__["compile_image"] = compile_fixture
        fixture(temp / name, manifest, code, adt, name)
        print("PASS", name, "EL3_SMCs", len(sequence), flush=True)
