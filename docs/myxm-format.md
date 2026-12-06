# `.myxm` package format — Myoxmyox V0.1

This document is the canonical specification for the `.myxm` game package format
used by Myoxmyox V0.1. The on-disk format is **byte-exact**; both the packer
(`tools/myxm-pack`) and the parser (`package/myx_package.c`) follow it, and a
cross-test (`tests/test_e2e.py`, driving the `myxm_check` helper built from
`tests/test_package_e2e.c`) packs with the Python tool and validates with the
C parser, including byte-exact re-extraction of binaries and resources.

## Conventions

- **Little-endian** for all integers.
- Explicit fixed widths only: `u8`, `u16`, `u32` (and `u64` where noted).
- No native struct dumps; all fields are serialized explicitly.
- **Never trust a length read from the file.** Every offset/length is
  bounds-checked against the file size using overflow-safe 64-bit arithmetic.

## Layout

```
+--------------------------------------------------------------+
| Header (fixed 64 bytes)                                      |
+--------------------------------------------------------------+
| Section table: `section_count` × 44 bytes                    |
+--------------------------------------------------------------+
| Section 0 payload (at section[0].offset)                     |
| ...                                                          |
| Section N payload (at section[N].offset)                     |
+--------------------------------------------------------------+
```

### Header (64 bytes)

| Offset | Field            | Type  | Notes                                       |
|--------|------------------|-------|---------------------------------------------|
| 0      | `magic[4]`       | u8[4] | ASCII `M Y X M` (`0x4D 0x59 0x58 0x4D`)    |
| 4      | `format_version` | u16   | `1` in V0.1                                 |
| 6      | `header_size`    | u16   | Size of header **including** section table  |
| 8      | `flags`          | u16   | Reserved; must be `0`                        |
| 10     | `section_count`  | u16   | Number of sections                           |
| 12     | `package_sha256` | u8[32]| SHA-256 over the **whole file** with these   |
|        |                  |       | 32 bytes zeroed                             |

The header is conceptually 12 bytes of fixed fields plus the 32-byte
`package_sha256`; the remaining bytes up to `header_size` are reserved (zero).

### Section table entry (44 bytes each)

| Offset (within entry) | Field        | Type   | Notes                                   |
|-----------------------|--------------|--------|-----------------------------------------|
| 0                     | `type`       | u16    | See section types below                 |
| 2                     | `offset`     | u32    | Absolute offset from file start         |
| 6                     | `length`     | u32    | Byte length of payload                  |
| 10                    | `hash[32]`   | u8[32] | SHA-256 over payload bytes `[offset, offset+length)` |

### Section types

| Type | Name       | Payload                                                     |
|------|------------|-------------------------------------------------------------|
| 1    | `METADATA` | TLV records (below)                                         |
| 2    | `ICON`     | PNG bytes (RGBA) used as the game icon                      |
| 3    | `RESOURCES`| Resource table + concatenated raw resource bytes            |
| 4    | `BINARY`   | Native-library table + concatenated shared-library bytes    |

Unknown section types are **skippable** for forward compatibility (validated by
hash, but not required to be understood by the runtime).

### METADATA body (TLV)

```
u16 record_count
repeat record_count times:
    u16 key_len;   u8 key[key_len]   (UTF-8)
    u16 val_len;   u8 val[val_len]   (UTF-8)
```

Well-known keys (all required unless marked optional):

| Key          | Meaning                                  | Example                |
|--------------|------------------------------------------|------------------------|
| `id`         | Reverse-DNS game id                      | `org.example.mygame`   |
| `name`       | Display name                             | `Block Walker`         |
| `version`    | Semantic version `MAJOR.MINOR.PATCH`     | `1.0.0`                |
| `author`     | Author name                              | `Myoxmyox`             |
| `description`| Short description                         | `Walk your character.` |
| `min_api`    | Minimum API level required (decimal u16) | `1`                    |
| `abis`       | Comma-separated supported ABIs           | `arm64-v8a,x86_64`     |
| `perms`      | Comma-separated requested permissions     | `""` (may be empty)    |
| `entry_abi`  | Game entry ABI version (decimal u16)     | `1`                    |

`icon_ref` is intentionally **not** used: the icon is carried in the dedicated
`ICON` section.

### RESOURCES body

```
u16 res_count
repeat res_count times:
    u16 name_len;  u8 name[name_len]   (UTF-8)
    u8  type        (0=other, 1=png, 2=text, 3=binary)
    u8  compression (0=none in V0.1)
    u32 data_offset (relative to the start of the RESOURCES section body,
                     i.e. byte 0 = the res_count field itself)
    u32 data_length
then: concatenated raw resource bytes (referenced by data_offset/length)
```

`data_offset` is relative to the **start of the RESOURCES section body**
(byte 0 = the `u16 res_count` field). Because the table is variable-length
(each entry is `2 + name_len + 1 + 1 + 4 + 4` bytes), the first resource's
`data_offset` equals `2 + Σ entry sizes`. The referenced bytes must lie
entirely inside the RESOURCES section (enforced by the parser). The same
convention applies to the BINARY section below.

### BINARY body

```
u16 lib_count
repeat lib_count times:
    u8  abi          (0=arm64-v8a, 1=x86_64, 2=armeabi-v7a)
    u16 name_len;    u8 name[name_len]   (UTF-8 soname, e.g. `libgame.so`)
    u16 entry_abi    (entry ABI version the library was built with)
    u32 data_offset  (relative to the start of the BINARY section body,
                     byte 0 = the lib_count field)
    u32 data_length
then: concatenated shared-library bytes
```

## ABI name mapping

| Name        | Id | Notes                                  |
|-------------|----|----------------------------------------|
| `arm64-v8a` | 0  | **Required** for Android               |
| `x86_64`    | 1  | Optional; used by the host/desktop build and emulators |
| `armeabi-v7a`| 2  | Reserved; not built in V0.1            |

## Validation rules (enforced by `myx_package_open` / `myx_package_validate`)

1. File size ≥ 64; `magic == "MYXM"`.
2. `format_version` within `[1, MYX_SUPPORTED_MAX_FORMAT]` (1). Newer, unknown
   versions are rejected with `MYX_PKG_E_VERSION`.
3. `header_size ≥ 64` and `header_size ≤ file_size`.
4. `section_count*44 + 64 ≤ header_size` (table fits in declared header).
5. For each section: `offset ≥ header_size`, `length ≤ MYX_MAX_SECTION`
   (256 MiB), `offset + length ≤ file_size` (64-bit sum, no overflow).
6. No two sections overlap (sort by offset; reject overlaps).
7. `package_sha256` matches recomputation with the field zeroed.
8. Each section `hash[32]` matches its payload.
9. METADATA present; required keys present; values valid UTF-8; `version` and
   `min_api` parse; `abis` non-empty; duplicate keys rejected.
10. `BINARY` present with ≥ 1 entry; at least one ABI supported by the runtime
    (`MYX_HOST_ABI` or the Android ABI); per-entry `entry_abi ≤
    MYX_SUPPORTED_ENTRY_ABI`. Resource/binary `data_offset + data_length` must
    lie within the owning section (no aliasing of other sections).
11. No duplicate resource names.
12. `icon` (PNG) optional but, if present, must be at least 1 byte and decodable
    by the PNG loader (soft check — format is reported, decode is lazy).

## Compatibility / forward-compatibility

- Unknown `section_type` values: validated by hash, otherwise ignored.
- Unknown METADATA keys: ignored.
- `flags`/`reserved` bytes: must be zero in V0.1; non-zero is a soft warning,
  not a hard error (so future flags can be introduced).

## Tools

- `tools/myxm-pack` — builds a `.myxm` from metadata + icon + resources + one or
  more native libraries. Writes the format above and computes all hashes.
- `tools/myxm-inspect` — dumps and verifies a `.myxm` (header, sections, hashes,
  metadata, ABI/API compatibility). Exits non-zero on any integrity failure.
