# Atari ST reference material

This index keeps the project’s local reference set small and points to primary
or maintained sources. No scanned manuals are copied here: their
redistribution terms are unclear or restrictive.

## API reference

**[TOS.HYP — The documentation for TOS](https://freemint.github.io/tos.hyp/en/index.html)** is the main API reference for the benchmark list. The online edition identifies itself as `tos.hyp`, dated November 1, 2026, and has dedicated sections for [GEMDOS](https://freemint.github.io/tos.hyp/en/gemdos_main.html), [BIOS](https://freemint.github.io/tos.hyp/en/bios_main.html), [XBIOS](https://freemint.github.io/tos.hyp/en/xbios_main.html), [VDI](https://freemint.github.io/tos.hyp/en/vdi_main.html), and [AES](https://freemint.github.io/tos.hyp/en/aes_main.html). Start there for call parameters, return values, and related structures.

The [TOS.HYP source repository](https://github.com/freemint/tos.hyp) is marked GPL-2.0. Its [source declaration](https://freemint.github.io/tos.hyp/en/references.html) says the contents draw on multiple books, manuals, magazines, and contributed material; treat it as a useful secondary reference, not a single-author Atari specification.

## Implementation and C bindings

- [EmuTOS source](https://github.com/emutos/emutos) and its [online manual](https://emutos.github.io/manual/) provide an inspectable, GPLv2 TOS-compatible implementation. Use it to understand one implementation’s behavior, not as proof that Atari TOS behaves identically. The NeoST image currently uses EmuTOS, not an Atari ROM.
- [FreeMiNT MiNTLib](https://github.com/freemint/mintlib) is the libc used by the toolchain. Its headers and implementation show the C-level bindings available to the program; they are not an independent specification of the underlying operating-system call. The MiNTLib project has its own licensing details; consult its license files before copying code.

## Applying these references to benchmarks

| Benchmark targets | Start with |
| --- | --- |
| GEMDOS memory, filesystem, process, `Sversion` | [GEMDOS](https://freemint.github.io/tos.hyp/en/gemdos_main.html) |
| `Rwabs` | [BIOS](https://freemint.github.io/tos.hyp/en/bios_main.html) |
| `Physbase`, `Getrez` | [XBIOS](https://freemint.github.io/tos.hyp/en/xbios_main.html) |
| `vro_cpyfm`, `v_gtext`, `v_pline`, `vr_recfl`, `vq_extnd` | [VDI](https://freemint.github.io/tos.hyp/en/vdi_main.html) |
| `wind_create`, `wind_delete`, `objc_draw`, `appl_find` | [AES](https://freemint.github.io/tos.hyp/en/aes_main.html) |

## Version, environment, and redistribution cautions

- Record the actual OS version (`Sversion`), machine model/RAM, and emulator or hardware with every result. TOS-compatible systems and later TOS versions add or change behavior; check the target version before relying on an extension.
- Record whether a measurement calls a GEMDOS/BIOS/XBIOS trap directly or goes through a MiNTLib/GEM binding. Wrapper and library work can contribute to the measured latency.
- AES and VDI results depend on the AES/VDI implementation, driver, workstation, resolution, and drawing area. Keep those conditions with the result.
- Run filesystem and `Rwabs` write tests only against disposable data or images; these calls can modify persistent media.
- The Atari Compendium is a useful historical cross-reference, but copies found online are marked “Not for Public Distribution.” Do not vendor or redistribute a copy without permission. Likewise, link to historical manual scans rather than committing them unless redistribution rights are clear.
