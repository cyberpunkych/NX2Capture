#!/usr/bin/env bash
# Structural checks for a Switch homebrew NRO (no hardware required).
set -euo pipefail
NRO="${1:-dist/NX2Capture-Vulkan.nro}"
ELF="${2:-}"
python3 - "$NRO" "$ELF" <<'PY'
import struct, pathlib, sys
nro_path = pathlib.Path(sys.argv[1])
elf_path = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else None
data = nro_path.read_bytes()
assert data[0x08:0x10] == b'HOMEBREW', data[0x08:0x10]
assert data[0x10:0x14] == b'NRO0', data[0x10:0x14]
assert data[:4] != b'\x7fELF', 'NRO must not be a renamed ELF'
nro_size = struct.unpack_from('<I', data, 0x18)[0]
assert len(data) >= nro_size, (len(data), nro_size)
print(f'OK {nro_path} size={len(data)} header_size={nro_size} magic=NRO0')
aset = data.find(b'ASET')
assert aset >= 0, 'ASET asset header missing'
print(f'OK ASET at {aset}')
if elf_path and elf_path.exists():
    elf = elf_path.read_bytes()
    assert elf[:4] == b'\x7fELF' and elf[4] == 2 and elf[5] == 1
    assert struct.unpack_from('<H', elf, 18)[0] == 183
    print(f'OK {elf_path} aarch64 ELF')
    for n in [b'sdmc:/switch/nx2-capture', b'vkCreateViSurfaceNN', b'NX2Capture-Vulkan']:
        assert n in elf, n
        print(f'OK ELF string {n!r}')
PY
sha256sum "$NRO"
ls -la "$NRO"
