# Flash EEPROM Emulation (power-loss safe)

![CI](https://github.com/mkinfe/flash-eeprom-emulation/actions/workflows/ci.yml/badge.svg)

A small C11 library that stores key/value data in on-chip NOR flash as if it were an EEPROM —
**safe against power loss at any instant**. Every value is either the old one or the new one
after a reset, never a mix, and no flash unit is ever programmed twice between erases.

Written for microcontrollers such as STM32L4/G4 (8-byte program unit with ECC), with a host
simulator that cuts the power in the middle of programs and erases to prove the claims.

## Features

- Key/value API: `ee_write`, `ee_read`, `ee_delete` (ids 0x0000–0xFFFE, values 1–256 bytes)
- **Wear levelling over a ring of 2–16 pages** (`EE_MAX_PAGES`, up to 255): every page is
  erased equally often, so N pages last N/2 times longer than two; blank pages are never re-erased
- Atomic updates: each record ends with a **commit unit** that must match exactly
- Unchanged values are not written again (saves flash endurance)
- CRC-16 on every record to detect data that changed after it was written
- No dynamic memory, no globals: everything lives in an `ee_t` instance
- Portable flash driver interface (`read` / `program` / `erase_page`), example STM32L4 port
- Built with `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror`; CI with gcc,
  clang, AddressSanitizer/UBSan and cppcheck

## Quick start

```c
#include "ee/eeprom_emul.h"

static ee_t ee;

void settings_example(const ee_config_t *flash_cfg)
{
    uint32_t boot_count = 0u;

    if (ee_init(&ee, flash_cfg) != EE_OK) {
        return;                                  /* flash driver failure */
    }
    (void)ee_read(&ee, 1u, &boot_count, sizeof boot_count, NULL);   /* EE_ERR_NOT_FOUND on first boot */
    boot_count++;
    (void)ee_write(&ee, 1u, &boot_count, sizeof boot_count);
}
```

The flash driver is three functions plus the page addresses — see
[`examples/stm32l4/ee_port_stm32l4.c`](examples/stm32l4/ee_port_stm32l4.c).

### Using more pages for wear levelling

```c
const ee_config_t cfg = {
    .flash      = { my_read, my_program, my_erase_page, NULL },
    .page_addr  = { 0x080FB000u, 0x080FB800u, 0x080FC000u, 0x080FC800u, 0x080FD000u,
                    0x080FD800u, 0x080FE000u, 0x080FE800u, 0x080FF000u, 0x080FF800u },
    .page_size  = 2048u,
    .page_count = 10u,      /* 2..EE_MAX_PAGES; 0 = 2 pages (older configurations) */
};
```

The pages are used as a ring in array order; they do not have to be contiguous, only
unit-aligned and non-overlapping. More pages do **not** add capacity — all live values must
still fit one page — they spread the erases over more flash.

## Design

```mermaid
flowchart LR
    subgraph Page["Flash page (e.g. 2 KB)"]
        R["RECEIVE unit<br/>magic + generation"] --> V["VALID unit<br/>magic + ~generation"] --> L["records ...<br/>(append-only log)"] --> F["erased space"]
    end
```

```mermaid
flowchart LR
    H["header<br/>id | len | data_crc | hdr_crc"] --> D["data<br/>0..256 bytes, 0xFF padded"] --> C["commit unit<br/>'CMIT' | data_crc | hdr_crc"]
```

- **Write:** append a record to the active page: header → data → commit unit (written last).
- **Read:** a RAM index (id → offset) built at `ee_init` points to the latest committed record;
  the CRC is checked on every read.
- **Page swap (garbage collection):** when the active page is full, the **next page of the
  ring** is erased (only if not blank), marked RECEIVE with `generation + 1`, the latest value
  of every id is copied, the new value is added, and the page is marked VALID. That single unit
  write is the commit point of the swap. Older pages stay as they are until the ring comes back
  to them, so each page is erased once per `page_count` swaps.
- **Mount:** of all pages with a valid RECEIVE + VALID pair the highest generation wins; its
  log is scanned, uncommitted records are skipped, a damaged header ends the log and forces a
  swap on the next write.

```mermaid
flowchart LR
    P0["page 0"] --> P1["page 1"] --> P2["page 2"] --> Pd["..."] --> Pn["page N-1"] --> P0
```

```mermaid
stateDiagram-v2
    [*] --> Erased
    Erased --> Receiving: write RECEIVE unit (gen+1)
    Receiving --> Valid: copies done, write VALID unit
    Receiving --> Erased: power cut → ignored, erased at next swap
    Valid --> Stale: next page of the ring becomes Valid with a higher generation
    Stale --> Erased: erased when the ring comes back to it
```

More detail and the reasoning behind each choice: [docs/DESIGN.md](docs/DESIGN.md).

## Power-loss safety

| Power cut during … | State after reset | Result |
|---|---|---|
| record header | header CRC fails → end of log, next write swaps pages | old value |
| record data | commit unit missing → record skipped | old value |
| commit unit | partly programmed → no exact match → skipped | old value |
| erase at the start of a swap | that page is not valid → ignored | all old values |
| copies into the new page | new page has no VALID unit → ignored | all old values |
| VALID unit of the new page | partly programmed → not valid → old page used | all old values |
| after the VALID unit | new page has the higher generation | all new values |

### Test results

`powercut_stress` performs random writes and deletes on 24 ids (1–64 bytes, 2 KB pages) and
cuts the power on every 4th operation — half of the cuts inside a record write, half inside a
page swap. A partly programmed unit has a random subset of its bits cleared; a partly erased
page has a random subset of its bits set. After every cut the device is re-mounted and **every**
id is compared with a RAM model.

| Seed | Operations | Power cuts | … in page swap | … in erase | Page swaps | Result |
|---:|---:|---:|---:|---:|---:|---|
| 42 | 1,000,000 | 70,927 | 11,235 | 738 | 54,368 | pass |
| 7 | 1,000,000 | 70,834 | 10,945 | 680 | 54,554 | pass |
| 1234 | 1,000,000 | 70,975 | 11,074 | 734 | 54,233 | pass |
| 99 | 1,000,000 | 70,744 | 11,005 | 715 | 54,328 | pass |
| 2026 | 1,000,000 | 70,923 | 11,198 | 690 | 54,347 | pass |
| 777 | 5,000,000 | 353,440 | 55,738 | 3,505 | 271,565 | pass |

The same test on a ring of pages (`powercut_stress <ops> <seed> <pages>`):

| Seed | Pages | Operations | Power cuts | Page swaps | Erases of the most worn page | vs. 2 pages | Result |
|---:|---:|---:|---:|---:|---:|---:|---|
| 42 | 2 | 1,000,000 | 70,927 | 54,368 | 32,494 | 1× | pass |
| 42 | 10 | 1,000,000 | 70,927 | 54,368 | 6,552 | 5.0× fewer | pass |
| 7 | 10 | 1,000,000 | 70,834 | 54,554 | 6,527 | 5.0× fewer | pass |
| 1234 | 16 | 1,000,000 | 70,975 | 54,233 | 4,089 | 7.9× fewer | pass |
| 777 | 10 | 5,000,000 | 353,440 | 271,565 | 32,509 | — | pass |

The 2-page run is identical to the table above: the ring changes nothing for existing
configurations.

No lost or mixed value and no second program of a unit in 18 million operations and ~1.27
million power cuts. 19 unit tests (3,220 checks) cover the API, page swaps, the page ring
(even wear, ring order, adding pages to existing data, power cuts inside ring swaps), full page,
full key table, damaged log tail, interrupted commit and corrupted data.

## Endurance

Each page swap costs one erase, and the ring spreads the swaps evenly over the pages. Writes
per swap ≈ `(page_size − 16 − live_bytes) / record_size`, where
`record_size = 16 + value length rounded up to 8`.

Lifetime ≈ `page_count × erase_cycles × writes_per_swap`.

Example: 2 KB pages, 8 values of 16 bytes (record 32 B, live data 256 B) → about 55 writes per
swap. With 10,000 erase cycles per page (check your device datasheet):

| Pages | Flash used | Writes over the lifetime |
|---:|---:|---:|
| 2 | 4 KB | 2 × 10,000 × 55 ≈ **1.1 million** |
| 10 | 20 KB | 10 × 10,000 × 55 ≈ **5.5 million** |
| 16 | 32 KB | 16 × 10,000 × 55 ≈ **8.8 million** |

Fewer or smaller live values give more writes per erase.

## Build and test

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/powercut_stress 1000000 42        # operations, seed
./build/powercut_stress 1000000 42 10     # ... on a ring of 10 pages
```

Options: `-DEE_SANITIZE=ON` (gcc/clang, Linux), `-DEE_MAX_KEYS=…` / `-DEE_MAX_DATA=…` /
`-DEE_MAX_PAGES=…` through `CMAKE_C_FLAGS` to change the limits.

## Porting

Provide `read`, `program` (aligned, multiple of 8 bytes) and `erase_page` for your flash
pages and pass them with the page addresses and `page_count` in `ee_config_t`. If your flash has
a different program unit, change `EE_UNIT_SIZE`. The STM32L4 example uses a ring of 10 pages and
also explains the ECC double-error NMI that a real port must handle when it reads a unit whose
programming was interrupted.

**Changing the number of pages on a device in the field:** adding pages is safe as long as the
existing pages keep their place at the start of `page_addr[]` (the newest valid page is found
wherever it is). Do not remove pages: the newest data may live on a removed page.

## When to choose this library

This library stores **independent key/value records**. A different, equally valid design stores
**one snapshot of a whole settings struct** per write. Both were run on the same simulator, flash
(10 × 4 KB pages) and workload; the numbers are struct updates per erase of the most worn page
(higher means longer flash life):

| How the data changes | Snapshot design | This library |
|---|---:|---:|
| 8 fields, one changes per write | 844 | 1,626 |
| 32 fields, one changes per write | 279 | 1,389 |
| 8 fields, all change together | 844 | 204 |
| 32 fields, all change together | 279 | 43 |

- Choose **this library** when single settings change independently, values have different sizes,
  or values are deleted: only the changed value is written.
- Choose a **snapshot design** when the whole struct changes together, or when all fields must stay
  consistent with each other: one record updates everything atomically. (Here each key is atomic,
  but an update of several keys is not.)

## Limitations and next steps

- Not thread-safe: call it from one context, or wrap it in a mutex.
- All live values together must fit one page (`EE_ERR_FULL` otherwise); more pages spread
  wear but do not add capacity.
- A page that fails to erase is not skipped yet: the write returns `EE_ERR_FLASH`.
- The STM32L4 port is an example and still needs the ECC NMI handling and a hardware test.

## License

MIT — see [LICENSE](LICENSE).
