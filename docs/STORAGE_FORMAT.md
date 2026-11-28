# IronSight Time-Series Binary Format (`.ists` v1)

IronSight stores historical sensor telemetry in a compact, append-only, CRC32-verified binary file (`%LOCALAPPDATA%\IronSight\telemetry.ists`) so external tools and developers can inspect monitoring history without requiring an external database engine.

All multi-byte integers and IEEE 754 `double` values are stored in **little-endian** byte order (`#pragma pack(push, 1)`).

## File Header (20 Bytes)

| Offset | Size | Type | Description |
| :---: | :---: | :--- | :--- |
| `0x00` | 4 | `char[4]` | Magic bytes: `"ISTS"` (`0x49 0x53 0x54 0x53`) |
| `0x04` | 4 | `uint32_t` | Format version (`1`) |
| `0x08` | 8 | `uint64_t` | File creation Unix timestamp in milliseconds |
| `0x10` | 4 | `uint32_t` | Reserved (`0`) |

## Record Stream (24 Bytes per Record)

Immediately following offset `0x14`, zero or more fixed-size `IstsRecord` entries appear sequentially:

| Offset | Size | Type | Description |
| :---: | :---: | :--- | :--- |
| `0x00` | 8 | `uint64_t` | Sample Unix epoch timestamp (milliseconds) |
| `0x08` | 4 | `uint32_t` | 32-bit FNV-1a hash of the UTF-8 sensor ID (e.g., `"cpu.load.total"`) |
| `0x0C` | 8 | `double` | IEEE 754 double-precision sensor measurement in canonical SI/base unit |
| `0x14` | 4 | `uint32_t` | IEEE 802.3 CRC32 (polynomial `0xEDB88320`) over bytes `0x00..0x13` |

## Integrity & Crash Recovery

- On `open()`, IronSight validates the magic header and truncates any incomplete trailing bytes (`(file_size - 20) % 24`) left by an unexpected power loss or crash.
- During queries, every record's CRC32 is verified; corrupted records are silently skipped rather than causing failures.
- When file size exceeds `tsdb_max_mb` (default 64 MB), IronSight automatically compacts the file by retaining the newest 70% of records.
