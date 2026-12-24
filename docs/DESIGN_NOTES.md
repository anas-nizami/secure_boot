# Design Notes

Decisions taken during implementation, and the reasoning behind them. Recorded
here so the choices are reviewable rather than implicit in the code.

---

## Memory layout

### Bootloader flash capped at 48 KB

The linker script limits the bootloader to sectors 0–2 rather than the full
1 MB. Growth past that boundary becomes a link error instead of silently
overwriting the sector beyond it. The cap is enforced now, before SHA-256 and
micro-ecc are linked in, so any future overrun is caught at build time.

The cap was originally 64 KB (sectors 0–3), chosen only because the address
arithmetic was tidy — the region ended neatly at 0x08010000. That stopped being
a free choice when the boot pointer was given sector 3 (0x0800C000). A 64 KB
bootloader may legally extend into that sector, and the overrun would corrupt
the pointer rather than fail to link. Worse, the sector then cannot be
write-protected, because the bootloader must write it, so the WRP range had to
narrow to 0–2 as well.

48 KB is therefore not a preference but a constraint: it is the largest cap
that keeps the bootloader entirely inside the write-protected range and
entirely out of the pointer sector. Current usage is around 10 KB, so the
limit is nowhere near binding.

### Bootloader heap set to zero

No dynamic allocation in the bootloader. Fragmentation and non-deterministic
allocation latency are very dangerous since the bootloader has no recovery path, and
an allocation failure at boot has nowhere to go.
All buffers are statically sized. Setting the heap to zero also turns any accidental dependency on
`malloc` into a link error.

The application's linker script is independent and unaffected — the bootloader
constrains only itself.

### Flash map

| Sector | Address      | Size        | Use                          | WRP |
| ------ | ------------ | ----------- | ---------------------------- | --- |
| 0–2    | 0x08000000   | 16 KB each  | Bootloader (48 KB cap)       | yes |
| 3      | 0x0800C000   | 16 KB       | Boot pointer                 | no  |
| 4      | 0x08010000   | 64 KB       | Rollback counter             | no  |
| 5      | 0x08020000   | 128 KB      | App slot A                   | no  |
| 6      | 0x08040000   | 128 KB      | App slot B                   | no  |
| 7–11   | 0x08060000   | 128 KB each | Unused                       | no  |

One sector per slot, rather than the three-sector 384 KB slots the layout
originally used. The application is a few kilobytes, so 128 KB is already two
orders of magnitude more than needed, and the real gain is that erasing a slot
becomes a single sector erase instead of three — one operation to get right,
and a shorter window in which a power loss leaves a slot partially erased.

The boundaries are asserted rather than trusted, because three places have to
agree about them — the bootloader's constants, the two applications' linker
scripts, and this document:

```c
_Static_assert(SLOT_A_ADDR + APP_SLOT_SIZE <= SLOT_B_ADDR, "slots overlap");
_Static_assert(BOOT_POINTER_BASE_ADDR + BOOT_POINTER_SECTOR_BYTES
               == ROLLBACK_COUNTER_BASE_ADDR, "sector 3/4 adjacency");
```

The first of those matters more than it looks. `APP_SLOT_SIZE` is the bound
checked against `img_len`, which is attacker-controlled. While the constant
still said 384 KB from a single-slot layout, a crafted header could make the
bootloader hash across both slots.

### Applications based at slot_base + 0x200, not at slot_base

0x08020200 for slot A, 0x08040200 for slot B. The 512-byte offset accommodates
the image header while keeping the application's vector table 512-byte aligned.
VTOR bits [8:0] are hardwired to zero on the Cortex-M4, and the F407 has 98
vectors (392 bytes), which rounds up to a 512-byte alignment requirement. A
128-byte header would place the vector table at 0x08020080 and VTOR would
silently refuse it — interrupts would then dispatch through the bootloader's
table with no fault to indicate why.

Both slot bases are themselves 512-byte aligned, so the same offset works for
either.

The alignment requirement is asserted in each application's linker script
rather than relied upon:

```ld
ASSERT(ORIGIN(FLASH) % 512 == 0, "App base must be 512-byte aligned for VTOR")
```

---

## Bootloader handoff

The transfer of control does four things in a fixed order, all of them
necessary:

1. **Mask interrupts** (`cpsid i`) — no interrupt may fire while the vector
   table and stack pointer are inconsistent with each other.
2. **De-initialise SysTick** — a timer interrupt during handoff would vector
   through a partially updated table.
3. **Relocate VTOR**, then **adopt the application's MSP** from word 0 of its
   vector table. The bootloader's stack is abandoned at this point; the two
   images share no RAM.
4. **`dsb` / `isb` before the branch** — the write to VTOR must land, and the
   pipeline must be flushed, before execution transfers. Without the barriers
   the branch can execute against a stale vector table. The failure is
   timing-dependent and does not reproduce reliably, which is precisely why the
   barriers are unconditional rather than added in response to a bug.

The branch target is word 1 of the application's vector table — its
`Reset_Handler`, not `main`. The application then runs its own startup: `.data`
copy, `.bss` zero, then `main`. It is a complete standalone program and is
unaware it was launched by a bootloader.

A note on omitting VTOR specifically: the handoff still succeeds without it,
and a polled application appears to run correctly. Only interrupt dispatch
breaks, and only once an interrupt is actually used. An LED blink test does not
exercise this, so the defect would surface much later and in an unrelated
subsystem.

---

## SHA-256

### Implemented from specification rather than imported

Hash functions can be validated exhaustively against published test vectors,
which makes a from-scratch implementation verifiable rather than merely
plausible. ECDSA is a different case — signature verification has
side-channel and input-validation failure modes that testing does not surface —
and a reviewed library (micro-ecc) is used there instead.

### Validating derived constants by regeneration

The round constants K[0..63] are the first 32 bits of the fractional parts of
the cube roots of the first 64 primes; the initial hash values H[0..7] use
square roots of the first 8 primes. Because they are *derived* rather than
arbitrary, they can be recomputed independently and diffed against the
transcribed table.

This matters because a single wrong hex digit produces a digest that is simply
incorrect, with nothing to indicate where the fault lies. Visual proofreading
against the same source page is unreliable — the eye repeats its own error.
Regeneration compares against an independent computation.

This is how the transposed digit in K[53] was located — the NIST vectors
reported a mismatched digest, but not which of 64 constants or four functions
was at fault. The technique generalises to any constant table with a generating
rule: CRC tables, trigonometric lookups, calibration curves.

### Padding buffer sized to the worst case, not runtime

`sha256_final` uses a fixed 72-byte padding buffer rather than a
variable-length array. 72 is the maximum, occurring at `buflen == 56`:
`(120 - 56) + 8`. The bound holds because `sha256_update` drains the buffer at
64 bytes, so `buflen` on entry to `final` is always 0–63.

VLAs are banned by MISRA and were removed from the Linux kernel for the same
reason: stack consumption depends on runtime data, and there is no failure path
to check. Where a worst case can be stated at design time, it should be.

### Streaming interface

`init` / `update` / `final` rather than a single call, because the bootloader
hashes flash in chunks. Stack usage stays flat regardless of image size, and
the hash state lives in a caller-provided context rather than in static storage.

---

## Verification ordering

Checks run cheapest-first: magic number, then image length bounds, then the
SHA-256 comparison, and (from Phase 3) signature verification. Malformed input
is rejected before any expensive computation.

The length field deserves particular attention. It is attacker-controlled data
read from flash, and an unbounded value would cause the bootloader to hash past
the end of the slot. It is validated against the slot size before use.

Every failure path terminates. There is no route from a failed check to the
jump — the refuse path signals and halts rather than returning to a caller that
might proceed.

---

## Boot pointer and A/B slots

Two application slots exist so that an update can be written without erasing
the image currently in use. Which one is active has to be recorded somewhere
that survives power loss, which means flash, which means the recording scheme
is constrained by what flash can do.

### Parity of a unary tally, not a stored slot number

Flash programming clears bits; only an erase sets them, and an erase works on
a whole sector. So "write B into a byte" works exactly once — switching back to
A would need a bit set again.

> This rule is not specific to the pointer — the rollback counter uses the same
> primitive and the same rule. See *One primitive, both tallies* at the end of
> this section.

The naive fix is to erase the sector on every switch back. That makes the two
directions wildly asymmetric: one is a byte program taking microseconds, the
other a sector erase taking on the order of a second, with a correspondingly
long window in which a power loss leaves the sector in a state the reference
manual does not define.

Instead the sector holds a unary tally — the count of leading bytes that are
not 0xFF — and the **parity** of that count selects the slot:

```c
count = cleared bytes, scanning from the base
slot  = (count & 1) ? SLOT_B : SLOT_A
```

A switch in either direction is the same operation: clear one more byte. No
erase, symmetric cost, and 16,384 switches before the sector is full.

### Partial writes count as cleared

A byte interrupted mid-program reads as neither 0xFF nor 0x00. It is counted as
cleared, and the next boot finishes the write to 0x00 — legal and idempotent,
since programming only clears bits further.

Counting it is the safe choice because of *when* the write is issued. The
pointer only moves after a staged image has passed hash and signature
verification, so committing to the switch activates an image that was already
proven good. The opposite rule would require setting the byte back to 0xFF,
which is impossible without an erase.

### Separate erase unit from the rollback counter

Sector 3 holds the pointer, sector 4 the rollback counter. They are deliberately
in different sectors. Sharing one would mean that exhausting or erasing either
destroys the other — and erasing the pointer would reset the rollback counter
to zero, handing an attacker exactly the downgrade the counter exists to
prevent. A slot switch must not be able to weaken an unrelated security
control.

### Exhaustion

When the count reaches the sector size the bootloader refuses further switches
and keeps booting the active slot, reporting the condition rather than erasing.
Erasing would work — 16,384 is even, so the erase lands back on slot A, which
was already active — but it introduces a one-second erase into the boot path
that cannot realistically be tested. A documented limit beyond any plausible
use is preferable to an untested recovery path.

### Not write-protectable

The bootloader has to write sector 3, so it cannot be covered by WRP. This is
the reason the protected range is 0–2 rather than 0–3. An attacker who can
write flash can therefore point the device at an empty slot — but every
signature check still runs on whichever slot is selected, so the result is a
device that refuses to boot, not one that runs unsigned code.

### Images are bound to a slot by their link address

The application is linked at an absolute address, so one binary cannot run from
both slots. A release is two binaries, `app_green` at 0x08020200 and
`app_orange` at 0x08040200, each signed separately.

A consequence worth knowing: an image flashed to the wrong slot verifies
perfectly — the signature covers bytes, not placement — and then branches into
nothing. The cheapest check is the reset vector at `slot_base + 0x204`, whose
value reveals which slot the image was linked for. During development this
caught both a wrong-address flash and two CubeIDE projects sharing one linker
script, neither of which produced an error at build or flash time.

**One primitive, both tallies.** The rollback counter and the boot pointer
are the same structure in different sectors, so they share one
implementation:

```c
uint32_t           unary_count (uint32_t base, uint32_t size);
flash_error_status unary_repair(uint32_t base, uint32_t size);
flash_error_status unary_clear (uint32_t base, uint32_t size, uint32_t n);
```

`rollback_get_count`, `rollback_increment`, `boot_pointer_get` and
`boot_pointer_switch` are wrappers over these. The reason to unify them was
not tidiness: the two scans originally disagreed about a byte interrupted
mid-program. The pointer tested `!= 0xFF`, so a partial counted; the counter
tested `== 0x00`, so a partial stopped the scan and was not counted.

For the counter that difference is a security bug. A power loss during an
increment left the version floor **one lower** than intended, and the check
is `version >= stored` — so an image that should have been refused as a
downgrade would have been accepted. The pointer's rule is the safe one, and
both now use it:

> A byte that is not 0xFF counts as cleared. An interrupted write can
> therefore only make the device stricter, never more permissive.

`unary_repair` runs at boot on both regions and finishes any partial byte by
programming it to `0x00`. Only the highest cleared byte can be partial, since
writes go in ascending order and only one is ever in flight. Finishing it is
idempotent — programming a partially cleared byte only clears bits further —
so a repair interrupted by another power loss simply happens again on the
next boot.

A repair failure is not fatal and the return value is deliberately not checked in main: the count is already read with the partial counted, which is the safe value, so the only consequence is that the region stays ambiguous until the next attempt.

A repair failure is not fatal and the return value is deliberately not
checked in `main`: the count is already read with the partial counted, which
is the safe value, so the only consequence is that the region stays
ambiguous until the next attempt.

### Counting stops at the first 0xFF

`unary_count` returns the length of the leading run of cleared bytes and
stops at the first `0xFF`. It does not scan the rest of the region.

Cleared bytes form a prefix by construction: both tallies are programmed in
order from the base, and neither sector is ever erased, so a gap cannot arise
in normal operation. An interrupted write leaves a partial byte at the end of
the run rather than a hole in the middle, and `unary_repair` finishes that
byte at the next boot.

Stopping early also keeps the read cheap. Sector 4 is 64 KB and
`rollback_get_count()` runs on every boot; scanning the whole region would
cost 65,536 reads to find a tally that is usually in single digits.

The one state where a prefix scan and a whole-region scan disagree is a
partially erased sector, where cleared bytes survive beyond the first `0xFF`.
That state is unreachable today because nothing erases sector 3 or sector 4.
**If a future update path ever erases either sector, this reading must be
revisited** — a prefix scan of a half-erased counter reads lower than the
value that was written, which is the permissive direction.

---

## Rollback protection

A validly signed but older image is refused. Signatures prove who built an
image, not whether it is still safe to run — the counter adds freshness.

**Storage.** Flash sector 4 (`0x08010000`, 64 KB) holds a unary tally:  
the stored version is the number of leading bytes that are not `0xFF`.
Flash programming can only clear bits, so incrementing means zeroing one more byte — no erase, no
read-modify-write.  
> Capacity: 65,536 increments.  

App updates never touch sector 4, so the counter survives them.

**Order of checks.**

- The version is compared only after the signature verifies. Before that it is untrusted flash.

**Header fields are signed.**

- The digest covers `magic, version, img_len,
reserved` as well as the body. An earlier version signed the body only,
which let the version be edited to jump the counter without breaking the
signature.

**Not the same thing as the boot pointer.**

- Both are unary tallies in flash and both only ever grow, which makes them easy to conflate. They answer different questions and move at different times:

| | boot pointer (sector 3) | rollback counter (sector 4) |
| --- | --- | --- |
| increments by | 1, always | version − stored |
| when | at update time, once the new image verifies | at boot, just before the handoff |
| read as | parity | magnitude |
| records | which slot is active | highest version ever run |

Merging them does not work even in principle. Slot selection needs exactly +1;
rollback needs +n, so a version jump of 2 would leave the parity unchanged and
the slot would never move. And advancing the rollback counter at update time
would burn the old version while the replacement is still unproven — if the new
image then failed, the previous working one would sit below the floor and be
refused, leaving no bootable slot.

**Known limitation.** The counter is advanced before handing control to the
application, since the bootloader never runs again afterwards. A new image
that fails at runtime therefore locks out the older working one. The planned
fix is a trial boot: the application confirms it is healthy before the
counter commits, with the MPU preventing the application from writing
sector 4 directly.

---

## Flash Write Protection (WRP) and Readout Protection (RDP)

Both are option-byte settings applied at provisioning, not permanent properties
of the device. During development the board runs unprotected, which is why the
protected range has to be verified when it is applied rather than assumed.

### Write Protection

In STM32CubeProgrammer, after connecting to the board, the OB (Option Bytes)
section enables Write Protection. Each sector has its own WRP bit. The
bootloader occupies sectors 0–2, so those three are protected, which prevents
any code — including the update path — from erasing or programming them.

Sector 3 is deliberately left unprotected. It holds the boot pointer, and the
bootloader has to write it on every slot switch. Protecting it would make the
switch fail silently: the program operation is rejected, the count never
advances, and the device keeps booting the same slot with nothing to indicate
why. This is the reason the bootloader's linker cap is 48 KB rather than 64 KB
— the cap and the protected range have to describe the same region.

![Setting the WRP](Image/Write_Protection.jpg)

*Figure 1: Selecting the WRP. Note: these screenshots were taken while the
bootloader still occupied sectors 0–3 and show that range. The current
configuration protects 0–2.*

![Error](Image/Modification_error.jpg)

*Figure 2: Error on re-flashing a write-protected bootloader sector*

### Read Protection

To prevent the stored firmware being read out, readout protection is set to
Level 1. Once enabled, a debugger cannot read flash — and, as it turns out,
cannot program it either, which is what forced the update path to go through
the bootloader's own authenticated channel rather than through SWD.

Returning to Level 0 to use the debugger again triggers a mass erase, so all
flash contents are lost in the process — including the rollback counter and the
boot pointer. Level 2 is never set anywhere in this project: it disables SWD
and JTAG permanently and cannot be undone.

---

## Testing

Four host-side suites run under `make test` and on every push and pull
request: SHA-256 against the NIST CAVS vectors, micro-ecc, a check that
`sign_image.py` and `img_header.h` agree on the header layout, and the flash
code against a fake that models program-only-clears-bits semantics.

`docs/TESTING.md` covers the seam that lets `flash.c` compile for both the
target and the host, what the flash model does and does not reproduce, and
the full case list.

Known gap: the SHA-256 vectors cap at 64 bytes, so the multi-block path in `sha256_update` is still untested.

---

## Tooling

AI assistance was used for debugging and code review during development. All
bootloader and cryptographic implementation code is my own. `tests/parser.c` is
AI-generated test-harness support code and is marked as such in that file; no
parser code is compiled into the target image.
