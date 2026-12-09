# Boot Sequence — power-on to application

**Date:** 14th Aug 2026

**Last reviewed:** 2nd Nov 2026 (boot pointer / A-B slots)

```text
reset → BOOT0 → vectors → bootloader main
                                  │
                          read sector 3 → slot_base
                                  │
              magic → len → hash → sig → version
                                  │
                           pass ──┴── fail
                            │          │
                       rollback++    red LED, halt
                            │
                        jump_to_app
```

## 1. Power-on reset

Reset circuitry releases the core once supply is stable.
  Reset circuitry - It ensures a clean, known starting state during power-up, brownouts, or external events.

   1. Brownouts - Its a hardware safety feature that prevents an STM32 microcontroller from executing an instruction if the voltage goes below a safety threshold.
       * Prevents flash/RAM corruption during operational dips.
       * Instantly forces a hardware reset at safer operating limits (~2.0V to 3.0V).

## 2. Boot mode selection

Hardware samples BOOT0/BOOT1 at the reset edge to decide what is aliased
to address 0x00000000:

| BOOT1 | BOOT0 | Aliased to 0x00000000 | Runs                    |
|-------|-------|-----------------------|-------------------------|
| x     | 0     | Main flash 0x08000000 | This bootloader         |
| 0     | 1     | System memory ROM     | ST DFU/UART loader      |
| 1     | 1     | SRAM 0x20000000       | Whatever is in RAM      |

On the Discovery board BOOT0 is jumpered low, so main flash is selected.

**Security note** : an attacker able to pull BOOT0 to high can reache ST's factory
loader and bypasses the bootloader entirely without touching its code.

## 3. Core fetches the first two vectors

The Cortex-M4 unconditionally reads:

* word 0 (offset 0x00) -> initial MSP
* word 1 (offset 0x04) -> initial PC (Reset_Handler)
  * The core has no knowledge of what is mapped there; BOOT0/BOOT1 decided that.

## 4. Bootloader Reset_Handler

Startup code copies from -> .data (present in flash) to RAM -> zeroes .bss  section -> and then branches to main().

## 5. Bootloader main()

* Initialises GPIO and clocks,
* Then we blink all the on-board LEDs once, as a proof-of-life indicator —
  * it confirms the bootloader started and reached main() before any verification runs.
* The routine must RETURN; if it loops forever the chain below is never reached.

## 6. Select the active slot

Before anything is verified, the bootloader has to decide *what* to verify.

Two application slots exist:

* **Slot A** : 0x08020000  sector 5   128 KB
* **Slot B** : 0x08040000  sector 6   128 KB

The slot that's active is recorded in sector 3 (0x0800C000, 16 KB) as a unary
tally: the count is the number of leading bytes that are not 0xFF.

* This could be both 0x00, 0xF0 or 0x0F.
* 0xF0 or 0x0F can happen if the clearing of bytes was interrupted.
* For example -> 00 00 0F F0 FF
  * We have 4 switches.

![Sector A](Image/Sector_A.png)

![Sector A](Image/Sector_b.png)

* count = number of cleared bytes, scanning from the base
* slot  = (count & 1) ? slot B : slot A
  * Using above example we will be using slot A since (4 & 1) = 0.

Parity rather than a stored slot number, because flash programming can only clear bits.
  
* Writing "B" into a byte works once. Switching back to "A" would need the bit set again, which requires erasing the whole sector — a ~1 second operation.
* This will cause a correspondingly long window in which a power loss leaves the sector undefined.
* Clearing one more byte costs microseconds and never needs an erase, and the parity of the count alternates on its own.

The same primitive as the rollback counter in sector 4, with one difference
that matters: the counter is read as a *magnitude*, the pointer as a *parity*.
They also move at different times — see step 11.

Sector 3 and sector 4 are separate erase units on purpose. If they shared one,
exhausting or erasing either would destroy the other, and erasing the pointer
would reset the rollback counter to zero — handing an attacker the downgrade
the counter exists to prevent.

The pointer sector is full when count reaches its size in bytes. The bootloader
then refuses to switch further and keeps booting the active slot, reporting the
condition rather than erasing.

* 16,384 switches is diffcult to achieve in this project, and an untested ~1 second erase in the boot path is a worse risk than the limit.

Sector 3 cannot be write-protected, because the bootloader has to write it.
WRP therefore covers sectors 0–2 only, and the bootloader's linker caps it at
48 KB so it cannot grow into the pointer region.

Everything from here on refers to `slot_base` — the address chosen by this
step — rather than to a fixed slot.

## 7. Read and validate the image header

The header occupies the 512 bytes at `slot_base`, immediately before the
application body.
It is passive data — no code, never executed — but it is
attacker-writable flash and is treated as untrusted input throughout.

Checks run cheapest first:

**Magic.** hdr->magic must equal 0x4E495A41 (AZIN). Erased flash reads 0xFFFFFFFF,
so this single comparison separates "no image present" from "image present".
Without it, img_len would read as 0xFFFFFFFF and the hash would run off the
end of flash.

**Length bounds.** img_len must be non-zero and fit within
APP_SLOT_SIZE - IMG_HEADER_SIZE. This is a security check, not a sanity
check: img_len is attacker-controlled.

Neither defends against a capable attacker, who would write a correct magic
and a plausible length. They defend against blank flash, partially written
flash, and a raw image flashed without a header.

## 8. Compute the image digest

SHA-256 over two regions, in order:

  1. the 16-byte header prefix — magic, version, img_len, reserved
  2. the application body — img_len bytes from `slot_base + 0x200`

The digest covers the header fields as well as the body.
An earlier version hashed the body alone, which left version and img_len unauthenticated: the
version could be edited with a hex editor without breaking the signature,
defeating the rollback counter entirely.

The hash excludes the header's own hash, sig and pad fields — the first
cannot cover itself, and the second is derived from it.

Flash is memory-mapped, so both regions are read through plain pointers.

## 9. Integrity check

memcmp against hdr->hash. A mismatch means the image changed after signing.

memcmp rather than a constant-time comparison: timing leakage matters when
the compared value is a secret being guessed byte by byte. The stored digest
is not secret — it is derived from an image the attacker already has — and
preimage resistance means partial-match information cannot be used to
construct a matching image.

This step is a cheap early-out, not the load-bearing check. It fails in
microseconds where signature verification takes hundreds of milliseconds.

## 10. Signature verification

uECC_verify(g_pubkey, computed, 32, hdr->sig, uECC_secp256r1())

Verified against the locally computed digest, never against hdr->hash.
Verifying against the stored value would make this check depend on step 9
having run correctly; against the computed value it is valid on its own terms.

The public key is compiled into bootloader flash, generated from
keys/public-key.pem at build time. Verification requires no random number
generator — it is deterministic over public values. The device only verifies
and never signs, so no entropy source is needed on target.

This is the step that establishes authenticity. Step 9 establishes only that
the image is intact; an attacker who modifies the body can recompute its
digest, but cannot produce a valid signature over it.

## 11. Rollback check

stored = number of leading 0x00 bytes in sector 4 (0x08010000)

  version <  stored   refuse — downgrade attempt
  version == stored   boot, write nothing
  version >  stored   write (version - stored) bytes of 0x00, then boot

Reached only after signature verification, because version is untrusted
until then.

Signatures prove authorship, not freshness. Without this check a genuinely
signed but known-vulnerable release could be reflashed and would pass every
preceding check.

The counter is advanced before the handoff, since the bootloader does not run
again afterwards. Known limitation: an image that fails at runtime therefore
locks out the previous working version. The intended fix is a trial boot
where the application confirms health before the counter commits, with the
MPU preventing the application from writing sector 4 directly.

Note the counter and the boot pointer are not the same mechanism and do not
move together:

  boot pointer (sector 3)   +1 byte, at UPDATE time, once the new image has
                            verified — it records which slot is active
  rollback counter (sec 4)  +n bytes, at BOOT time, just before the handoff —
                            it records the highest version ever run

Advancing the rollback counter at update time instead would burn the old
version while the replacement is still unproven: if the new image then failed,
the previous working one would be below the floor and refused, leaving no
bootable slot.

## 12. Refuse path

Any failed check calls refuse(), which drives the red LED and halts. There is
no path from a failed check to the handoff — the function does not return.
This is the property the whole design rests on.

## 13. Branch to the application's Reset_Handler

```c
entry = *(uint32_t *)(slot_base + 0x204)  (word 1 of the app's vector table)
```

Note: this is the Reset_Handler, NOT main(). The address is odd — bit 0
set indicates Thumb state. Branching to an even address faults, as the
M4 has no ARM mode.

That word is also a useful diagnostic. Because the application is linked at an
absolute address, the entry point reveals which slot the image was built for:
an image linked for slot A reads 0x0802xxxx, one linked for slot B reads
0x0804xxxx. Reading slot_base + 0x204 in a memory view is the fastest way to
catch an image flashed to the wrong slot, or two projects sharing one linker
script — both of which have happened during development and neither of which
produces an error at build or flash time.

## 14. Application startup runs

The app performs its own .data copy and .bss zero, then branches to its
main(). Steps 4-5 repeat for the second image. The application is a
complete standalone program and is unaware it was launched by a
bootloader.
