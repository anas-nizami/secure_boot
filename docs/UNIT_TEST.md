# Testing

How the flash code is tested without a board, why the seam in `flash.h`
exists, and what the host-side flash model does and does not reproduce.

---

## Two builds of one file

`flash.c` is compiled twice from the same source. Nothing in it is
conditionally compiled; the difference lives entirely in `flash.h`.

| | Target build | Host build |
| ------------- | ---------------------- | ----------------------- |
| Compiler      | `arm-none-eabi-gcc`    | `gcc`                   |
| Driven by     | CubeIDE                | `make run_flash`        |
| `HOST_TEST`   | undefined              | defined                 |
| Byte accesses | direct load/store      | calls into `fake_flash` |
| Backing store | flash sectors on F407  | `uint8_t mem[1 MB]`     |
| Entry point   | `main.c`               | `flash_test.c`          |

```
  TARGET BUILD                        HOST BUILD

  main.c                              flash_test.c
    |                                   |
    v                                   v
  +-----------------+                 +-----------------+
  |    flash.c      |                 |    flash.c      |   same file
  |  unary_count()  |                 |  unary_count()  |   same source
  |  unary_clear()  |                 |  unary_clear()  |   same lines
  +--------+--------+                 +--------+--------+
           | FLASH_READ_8 / WRITE_8             |
           v  (macro -> #else)                  v  (macro -> #ifdef)
   *(volatile uint8_t *)addr           fake_flash.c
           |                                    |
           v                                    v
   +---------------+                     uint8_t mem[]
   | FLASH SECTOR  |                      in host RAM
   |   on F407     |
   +---------------+

  fake_flash.c not compiled           main.c not compiled
```

The arrows only ever point one way: the test calls `flash.c`, and `flash.c`
reaches the fake without knowing it exists. `fake_flash.c` includes nothing
from `flash.c` and calls nothing in it.

---

## The seam

A single `#ifdef HOST_TEST` in `flash.h` wraps five macro definitions and
nothing else. The enums and every function prototype sit outside the guard,
because both builds need them identically.

| Macro | Target | Host |
| ---------------- | -------------------------------- | ------------------------ |
| `FLASH_KEYR`     | `*(volatile uint32_t *)(base+04)`| `g_fake_regs[1]`         |
| `FLASH_SR`       | `*(volatile uint32_t *)(base+0C)`| `g_fake_regs[3]`         |
| `FLASH_CR`       | `*(volatile uint32_t *)(base+10)`| `g_fake_regs[4]`         |
| `FLASH_READ_8`   | `*(const volatile uint8_t *)(a)` | `fake_flash_read(a)`     |
| `FLASH_WRITE_8`  | `*(volatile uint8_t *)(a) = v`   | `fake_flash_write(a, v)` |

Both branches must define the same five names. A name present in one branch
and missing from the other breaks that build at its first use.

The guard's polarity is deliberate: the hardware path is what you get when
nothing is defined. A forgotten `-DHOST_TEST` produces a host binary that
dereferences `0x0800C000` and dies immediately. The inverse polarity would
produce firmware whose flash writes land in RAM — the device would boot, the
counters would read back correctly, and nothing would survive a power cycle.

### Cost on the target

Converting the five access sites to macros changed `text` from 10816 to
10808 bytes. The reduction is address arithmetic, not a semantic change:
`unary_repair` lost a local that existed only to be dereferenced once, and
`unary_count` lost a hoisted pointer.

Both `#else` macros retain `volatile`. Without it the compiler could cache a
flash read across the BSY polling loop or discard a store it believed dead —
and the resulting firmware bug would be invisible to every host test, since
the host path never sees those macros.

---

## The fake

`tests/Flash_Test/fake_flash.c` models a 1 MB array based at `0x08000000`,
so `BOOT_POINTER_BASE_ADDR` and `ROLLBACK_COUNTER_BASE_ADDR` work unchanged.
One megabyte of host memory is free; keeping the real addresses avoids a
second set of constants that could drift from the first.

### Programming only clears bits

```c
mem[addr - FAKE_FLASH_BASE] &= value;
```

This single line is the reason the fake exists. NOR flash programming can
drive a 1 to 0 and never the reverse; only a sector erase restores `0xFF`.
A model that assigned instead of masking would be more permissive than the
hardware, and the test suite would pass against code that corrupts a real
device. That failure mode is worse than having no tests, because it looks
like coverage.

### Bounds violations abort

`fake_flash_read`, `fake_flash_write` and `fake_flash_erase` each begin with
`assert(in_range(addr))`. No test expects an out-of-range access, so there is
no reason to return a sentinel and continue. A returned `0x00` would be
counted as a cleared byte by `unary_count` and yield a plausible, wrong
answer; `0xFF` would read as erased and do the same more quietly.

`assert` is used rather than a sanitizer because it works on every toolchain.
MinGW ships no `libasan`, so AddressSanitizer is available only in CI.
`-DNDEBUG` must stay out of the flash test target: it compiles every one of
these checks to nothing.

### Controller behaviour

Two behaviours of the real flash controller had to be taught to the fake.
Both were found by running the tests, not by reading the reference manual.

**Status register is write-one-to-clear.** `flash_begin` ends its setup with
`FLASH_SR = clear_error_mask`. On the F407 writing a 1 to an error bit clears
it, so the register lands at zero. Against a plain `uint32_t` the same line
*sets* every error flag it meant to clear, and the first programming loop
aborts with `FLASH_PROGRAMMING_ERROR`. `op_complete()` now writes what a
successful operation actually leaves behind — EOP set, errors clear, BSY
clear — and is called from `fake_flash_write` and `fake_flash_erase`.

**The KEYR sequence clears LOCK.** `flash_begin` writes two unlock keys and
then checks `FLASH_CR[31]`. Writing those keys to an array element does
nothing, so every operation after the first returned `FLASH_LOCKED` — the
teardown in `unary_clear` sets LOCK on the way out. The two writes are now
behind `flash_unlock()` in `flash.c`, which the host build redirects to
`fake_flash_unlock()`.

### What is deliberately not modelled

The fake reproduces *outcomes*, not the register protocol. If `flash.c` wrote
the wrong mask to `FLASH_SR`, or skipped clearing errors entirely, the tests
would not notice.

This is accepted because the register handling is exercised on hardware every
time the board boots, and because the alternative — routing every register
access through accessor functions — would make `flash.c` materially worse on
the target side in exchange for coverage of code that is already proven.

Also not modelled: programming time, BSY asserted during an operation, the
single-bank instruction-fetch stall, and PSIZE/voltage constraints.

---

## Running the tests

```
make run_flash      # build and run the flash suite
make test           # SHA-256, micro-ecc, format sync, flash
```

CI runs four jobs on every push and pull request. The flash job does two
things:

1. `make run_flash SAN_FLASH="-fsanitize=address,undefined"` — the host
   suite under AddressSanitizer and UBSan, neither of which is available on
   a MinGW toolchain.
2. Cross-compiles `flash.c` for Cortex-M4 **without** `-DHOST_TEST`.

The second step is the only automated check that the `#else` branch still
builds. Without it, a host-side edit could break the target path and nobody
would find out until the next time CubeIDE was opened.

---

## Test cases

> The harness is in place; the cases below are the planned set. Only the
> smoke test is currently implemented.

`BP` is `BOOT_POINTER_BASE_ADDR`, `RB` is `ROLLBACK_COUNTER_BASE_ADDR`.
`seed(base, n, partial)` resets the fake, clears `n` bytes, and optionally
leaves `0x0F` at index `n` to represent a write interrupted mid-byte.

Cases that assert "writes nothing" need a write counter in the fake —
`fake_flash_writes()`, reset by `fake_flash_reset()`. The power-loss tier
needs `fake_flash_fail_after(n)`, which lands write `n` partially and ignores
every write after it.

Region-level cases use a `size` of 8 rather than the real sector size. The
primitives take `size` as a parameter, so the boundary behaviour is testable
at any scale; the small value keeps the assertion readable. Only the wrapper
functions, which bake in `BOOT_POINTER_SECTOR_BYTES`, need the real size.

### `unary_count`

| # | Setup | Expect |
| - | ------------------------------- | ------------------------------ |
| 1 | erased region                   | 0                              |
| 2 | `seed(BP, 3)`                   | 3                              |
| 3 | `seed(BP, 3, partial)`          | 4 — a partial byte counts      |
| 4 | `seed(BP, 8)`, size 8           | 8                              |
| 5 | clear index 0 and 2 only        | see *Open decisions* below     |

### `unary_clear`

| # | Setup | Expect |
| -- | ------------------------------ | ------------------------------- |
| 6  | `seed(BP, 2)`, clear 3         | `FLASH_SUCCESS`, count 5        |
| 7  | `seed(BP, 3)`, clear 0         | `FLASH_SUCCESS`, zero writes    |
| 8  | `seed(BP, 3, partial)`, clear 0| repairs byte 3, exactly 1 write |
| 9  | erased, clear 8 over size 8    | success — exact fill is legal   |
| 10 | `seed(BP, 8)`, clear 1, size 8 | `VERSION_UPDATE_COUNT_FULL`, zero writes |
| 11 | `seed(BP, 6)`, clear 3, size 8 | `VERSION_UPDATE_COUNT_FULL`, zero writes |
| 12 | `seed(BP, 3, partial)`, clear 2| repairs and advances: count 6   |
| 13 | clear 3, then clear 3 again    | count 6                         |

Case 11 matters most: the region cannot be left half-filled by a request
that was always going to overflow.

### `unary_repair`

| # | Setup | Expect |
| -- | ---------------------- | ----------------------------------- |
| 14 | erased region          | `FLASH_SUCCESS`, zero writes        |
| 15 | `seed(BP, 3)` clean    | `FLASH_SUCCESS`, zero writes        |
| 16 | `seed(BP, 3, partial)` | byte 3 becomes `0x00`, count stays 4|
| 17 | repair twice           | second call writes nothing          |

### Wrappers

These use the real sector sizes. Filling 16 KB byte by byte on a host takes
microseconds, so there is no reason to shrink anything.

| # | Setup | Expect |
| -- | ---------------------------------- | ------------------------- |
| 18 | erased                             | `boot_pointer_get()` is 0 |
| 19 | `boot_pointer_switch()`            | count 1                   |
| 20 | switch twice                       | count 2, parity back to A |
| 21 | fill all 16384, then switch        | `BOOT_POINTER_FULL`       |
| 22 | `rollback_increment(0)`            | success, zero writes      |
| 23 | `rollback_increment(5)`            | count 5                   |
| 24 | `rollback_increment(257)`          | `VERSION_MAX_EXCEEDED`    |
| 25 | clear in BP, then read RB          | RB unchanged, and inverse |

Case 25 is the security-relevant one. Sector 3 and sector 4 are adjacent, so
a bound error in `unary_clear` writing from the pointer region into the
counter region would silently raise or lower the rollback floor.

### Power loss

| # | Setup | Expect |
| -- | ---------------------------------------- | --------------------- |
| 26 | cut at each offset 1..6 during `clear 6`, then repair | count never decreases |
| 27 | after any interrupted write              | at most one partial byte |
| 28 | after repair                             | no partial byte remains  |

Case 26 is the reason to build this harness. The interrupted-write path was
verified once by hand with CubeProgrammer; six cut points now run on every
push. The asymmetry is deliberate — an interrupted write can only make the
device stricter, never more permissive — and a regression here would be a
security bug rather than a cosmetic one.

---

## Open decisions

### Hole detection in `unary_count`

`unary_count` scans the whole region and counts every byte that is not
`0xFF`. A region of `00 FF 00` therefore returns 2.

`BOOT_SEQUENCE.md` states that cleared bytes form a prefix, and that a hole
means the sector is mid-erase or has been tampered with — which implies the
count should stop at the first `0xFF` and return 1, with the hole reported.

The code and the documentation disagree. Case 5 cannot be written until one
of them is changed, and whichever number is chosen becomes the specification.