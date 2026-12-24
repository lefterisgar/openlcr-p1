"""Build the OpenLCR-P1 Cortex-M0 C firmware with Clang + LLD.

Used by ``tools/openlcr.py build`` and the host build tests.
"""

import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

BASE = 0x08001800
MSP_TOP = 0x200018C8
APP_LIMIT = 0x0800FE00
VECTOR_WORDS = 48
HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
FIRMWARE_DIR = ROOT / "firmware"
C_DIR = FIRMWARE_DIR / "c"
SRC_DIR = C_DIR / "src"
INCLUDE_DIR = C_DIR / "include"
LD_SCRIPT = C_DIR / "lcrp1.ld"


def _candidate_xilinx():
    xilinx = Path.home() / "Xilinx" / "2025.2"
    bin_dir = xilinx / "lnx64" / "tools" / "clang-16" / "bin"
    return bin_dir / "clang", bin_dir / "ld.lld", xilinx / "Vivado" / "lib" / "lnx64.o"


def find_toolchain():
    """Return (clang_path, lld_path, extra_env). Supports env overrides and
    the locally installed Xilinx Clang 16/LLD fallback."""
    x_clang, x_lld, x_lib = _candidate_xilinx()
    env_clang = os.environ.get("OPENLCR_CLANG")
    env_lld = os.environ.get("OPENLCR_LLD")

    clang = Path(env_clang) if env_clang else None
    if clang is None:
        which = shutil.which("clang")
        if which:
            clang = Path(which)
    if clang is None and x_clang.is_file():
        clang = x_clang
    if clang is None and os.name == "nt":
        # The LLVM installer does not add itself to PATH by default.
        llvm = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "LLVM" / "bin" / "clang.exe"
        if llvm.is_file():
            clang = llvm

    lld = Path(env_lld) if env_lld else None
    if lld is None:
        which = shutil.which("ld.lld")
        if which:
            lld = Path(which)
    if lld is None and clang is not None:
        sibling = clang.with_name("ld.lld" + clang.suffix)
        if sibling.is_file():
            lld = sibling
    if lld is None and x_lld.is_file():
        lld = x_lld

    if clang is None or not clang.is_file():
        raise RuntimeError("Clang not found; set OPENLCR_CLANG or install Clang")
    if lld is None or not lld.is_file():
        raise RuntimeError("ld.lld not found; set OPENLCR_LLD or install LLD")
    if not LD_SCRIPT.is_file():
        raise RuntimeError(f"linker script missing: {LD_SCRIPT}")

    env = os.environ.copy()
    path_parts = [str(clang.parent), str(lld.parent)]
    if env.get("PATH"):
        path_parts.append(env["PATH"])
    env["PATH"] = os.pathsep.join(path_parts)

    # Xilinx's sibling LLVM binaries need its bundled Boost/SQLite libraries.
    if x_lib.is_dir() and (clang == x_clang or lld == x_lld):
        ld_paths = [str(x_lib)]
        if env.get("LD_LIBRARY_PATH"):
            ld_paths.append(env["LD_LIBRARY_PATH"])
        env["LD_LIBRARY_PATH"] = os.pathsep.join(ld_paths)
    return clang, lld, env


def include_dirs():
    dirs = [INCLUDE_DIR]
    dirs.extend(sorted(p for p in INCLUDE_DIR.rglob("*") if p.is_dir()))
    return dirs


def src_files():
    # Sort by basename so moving a source between domain folders does not
    # change link order or the byte-identical firmware image.
    files = sorted(SRC_DIR.rglob("*.c"), key=lambda p: p.name)
    if not files:
        raise RuntimeError(f"no C sources found under {SRC_DIR}")
    return files


def elf_to_binary(elf):
    """Lay out the allocated, file-backed sections of an ELF32 image from BASE."""
    if not elf.startswith(b"\x7fELF\x01\x01\x01"):
        raise ValueError("linked output is not an ELF32 little-endian file")
    shoff = struct.unpack_from("<I", elf, 32)[0]
    entsize, count = struct.unpack_from("<HH", elf, 46)
    image = bytearray()
    for index in range(count):
        _, kind, flags, addr, offset, size = struct.unpack_from("<6I", elf, shoff + index * entsize)
        if not flags & 0x2 or kind == 8 or size == 0:  # SHF_ALLOC, SHT_NOBITS
            continue
        start = addr - BASE
        if start < 0 or addr + size > APP_LIMIT:
            raise ValueError(f"section at 0x{addr:08X} is outside the application window")
        if len(image) < start + size:
            image.extend(bytes(start + size - len(image)))
        image[start:start + size] = elf[offset:offset + size]
    return bytes(image)


def build(directory, verbose=False, build_date=None):
    clang, lld, env = find_toolchain()
    directory.mkdir(parents=True, exist_ok=True)
    compile_flags = [
        "--target=thumbv6m-none-eabi",
        "-mcpu=cortex-m0",
        "-mthumb",
        "-std=c11",
        "-g0",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-ident",
        "-fno-asynchronous-unwind-tables",
        "-fno-unwind-tables",
        "-fomit-frame-pointer",
        "-ffunction-sections",
        "-fdata-sections",
        "-Wall",
        "-Wextra",
        "-Werror",
        *[f"-I{d}" for d in include_dirs()],
    ]
    if build_date:
        compile_flags.append(f'-DOPENLCR_BUILD_DATE="{build_date}"')
    link_common = [
        "--target=thumbv6m-none-eabi",
        "-mcpu=cortex-m0",
        "-mthumb",
        "-nostdlib",
        "-fuse-ld=lld",
        f"--ld-path={lld}",
        f"-Wl,-T,{LD_SCRIPT}",
        "-Wl,--gc-sections",
        "-Wl,--build-id=none",
        "-Wl,--fatal-warnings",
    ]

    with tempfile.TemporaryDirectory(prefix="openlcr-c-") as tmp:
        tmpdir = Path(tmp)
        objects = []
        # Keep cycle/timing-sensitive acquisition/capture drivers at -Os;
        # compress UI/logic modules and SysTick-delayed LCD with -Oz.
        oz_files = {"render.c", "menu.c", "manual.c", "main.c",
                    "ir.c", "ir_decode.c", "nec_decode.c", "dht.c",
                    "dht_decode.c", "settings.c", "storage.c", "math.c",
                    "inputs.c", "runtime.c", "ui_assets.c", "ui_text.c",
                    "inductance_tables.c", "probe.c", "calibration.c",
                    "adc.c", "board.c", "lcd.c", "pc_codec.c", "pc_link.c"}
        for source in src_files():
            obj = tmpdir / (source.stem + ".o")
            opt = "-Oz" if source.name in oz_files else "-Os"
            cmd = [str(clang), *compile_flags, opt, "-c", str(source), "-o", str(obj)]
            if verbose:
                print(" ".join(cmd))
            subprocess.run(cmd, check=True, env=env)
            objects.append(obj)

        elf_path = directory / "openlcr.elf"
        map_path = directory / "openlcr.map"
        raw_path = directory / "openlcr.bin"
        link_elf = [
            str(clang), *link_common,
            f"-Wl,-Map,{map_path}",
            *[str(obj) for obj in objects],
            "-o", str(elf_path),
        ]
        if verbose:
            print(" ".join(link_elf))
        subprocess.run(link_elf, check=True, env=env)

    # Extract the raw image from the ELF instead of linking a second time with
    # --oformat=binary, which newer LLD (seen with 18 and 23) rejects here.
    raw = elf_to_binary(elf_path.read_bytes())

    if len(raw) < VECTOR_WORDS * 4 or BASE + len(raw) > APP_LIMIT:
        raise ValueError("firmware exceeds the application window before the persistence page")
    vectors = list(struct.unpack_from(f"<{VECTOR_WORDS}I", raw, 0))
    if vectors[0] != MSP_TOP:
        raise ValueError(f"unexpected initial SP 0x{vectors[0]:08X}")
    if (vectors[1] & 1) == 0:
        raise ValueError("reset vector is not a Thumb address")
    for slot, vector in enumerate(vectors):
        if slot == 0:
            continue
        if vector == 0:
            if slot < 16:
                continue
            raise ValueError(f"external vector slot {slot} is zero")
        if (vector & 1) == 0 or not (BASE + VECTOR_WORDS * 4 <= (vector & ~1) < BASE + len(raw)):
            raise ValueError(f"invalid vector in slot {slot}: 0x{vector:08X}")

    elf = elf_path.read_bytes()
    e_type, e_machine, _, e_entry = struct.unpack_from("<HHII", elf, 16)
    if (e_type, e_machine) != (2, 40) or e_entry != vectors[1]:
        raise ValueError("ELF header/entry does not match raw vector table")

    raw_path.write_bytes(raw)
    digest = hashlib.sha256(raw).hexdigest()
    print(f"Built OpenLCR firmware ({len(raw)} bytes at 0x{BASE:08X}, reset 0x{vectors[1]:08X}, SHA-256 {digest})")
    if verbose:
        print(f"clang={clang} lld={lld} ld_script={LD_SCRIPT}")
    return raw, elf_path
