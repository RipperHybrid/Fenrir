# Porting Fenrir to a new device

This guide covers the device-specific work needed to add a MediaTek device to this fork. The exploit itself and the original research are from [Fenrir](https://github.com/R0rt1z2/fenrir) by [R0rt1z2](https://github.com/R0rt1z2).

A port has two independent parts:

1. Byte patches that disable verification and spoof the boot state.
2. Optional payload stages that run code from unused areas of the LK image.

The byte patches are enough to boot and pass integrity checks. Payload stages add the custom fastboot command and the boot info line.

## 1. Confirm the device is vulnerable

The Preloader must skip verification of `bl2_ext` when `seccfg` is unlocked. Check an `expdb` dump or UART log for:

```text
[PART] img_auth_required = 0
[PART] Image with header, name: bl2_ext, addr: FFFFFFFFh, mode: FFFFFFFFh, size:654944, magic:58881688h
[PART] part: lk_a img: bl2_ext cert vfy(0 ms)
```

If `bl2_ext` is verified while unlocked, the standard exploit path does not apply. A few devices skip verification even when locked, but treat that as an exception and verify it on your own hardware.

You need an unlocked bootloader to flash the patched LK. Back up the stock image before flashing.

## 2. Extract the LK image

Place the stock bootloader image at `bin/<codename>.bin`. The injector expects the full LK container, not a raw partition.

Use the `liblk` dependency from `requirements.txt` to inspect the container and dump the `lk` partition:

```python
from liblk.image import LkImage

image = LkImage("bin/galaga.bin")
for name, part in image.partitions.items():
    print(name, len(part.data), hex(part.header.memory_address), part.lk_address)

with open("galaga-lk.raw", "wb") as f:
    f.write(image.partitions["lk"].data)
```

Record the `lk` load address. For `galaga` it is `0xFFFF000050700000`. All stage and pivot addresses are absolute virtual addresses in that mapping.

## 3. Find the byte patches

Open `<codename>-lk.raw` in an AArch64 disassembler at the LK base address. Locate the functions by their strings, error messages, and callers, then record the exact bytes around the branch or store you need to change.

The patch names in `injector/devices.py` are conventional, not fixed. A typical port uses a subset of these:

| Name | Purpose | What to look for |
|------|---------|------------------|
| `sec_get_vfy_policy` | Make the verification policy return success | Function entry or policy check |
| `bypass_security_control` | Skip the security error branch | Conditional branch after a security check |
| `bypass_lock_control` | Skip the lock error branch | Conditional branch after a lock check |
| `spoof_lock_state` | Report `LKS_LOCK` | Lock state getter |
| `force_green_state` | Store `BOOT_STATE_GREEN` | Store to the boot state global |
| `spoof_get_sboot_state` | Report secure boot enabled | `sec_cfg_get_sboot_state` or equivalent |
| `avb_allow_verification_error` | Set `AVB_SLOT_VERIFY_FLAGS_ALLOW_VERIFICATION_ERROR` | AVB flag setup |
| `dont_relock_seccfg` | Stop LK from relocking `seccfg` | Relock path |

Guidelines:

- Patch only the `lk` partition when the same pattern also appears in `bl2_ext` or `aee`.
- Use `MatchMode.ALL` only when every match should be changed. Use `MatchMode.FIRST` when only one site is correct.
- Keep instruction replacements the same length as the pattern. The injector supports a longer replacement, but equal length is easier to verify.
- Prefer a short, unique byte pattern around the instruction. A single instruction is rarely unique.
- Test patch mode first. Payload stages make boot crashes harder to diagnose.

## 4. Add the device to the injector

Add a `Device` entry to `injector/devices.py`. The first argument is the device name used by the CLI, the payload directory, and the `bin/<name>.bin` lookup in `build.sh`. The second argument is only a display name.

```python
Device(
    '<codename>',
    '<Device name>',
    {
        'sec_get_vfy_policy': PatchStage(
            'sec_get_vfy_policy',
            pattern='<original bytes>',
            replacement='<patched bytes>',
            partition='lk',
            match_mode=MatchMode.ALL,
            description='Do not enforce secure boot policy',
        ),
        # Add the other PatchStage entries here.
    },
    cert_bypass=CertBypass.OVERRIDE,
),
```

Use the existing `galaga` entry in the same file as a complete example. Most devices use `CertBypass.OVERRIDE`. Use `CertBypass.WRAP` for older seclib variants that need the wrapped certificate layout.

## 5. Add the payload stages (optional)

Payload stages are not required for the exploit. They are useful when you want custom fastboot commands or an info screen change.

A stage is a small blob linked at a fixed virtual address and reached by replacing one `bl` instruction. The injector writes the blob at `base` and rewrites the `bl` at `pivot` to jump to `base`. The stage must either call the original function before it returns, or return directly when the skipped call is non-essential, such as a log line.

### Choose a cave

- Prefer code for hardware the device does not use. On UFS devices, eMMC functions are common dead code.
- Confirm there are no live callers, no `adrp` and `add` references that form the address, no pointer table entries, and no live branch into the range.
- Confirm the range is large enough for the built payload and does not overlap another stage.
- Keep the base inside the `lk` partition and within `bl` range of the pivot.
- Keep the base 16-byte aligned. `objcopy -O binary` emits from the section VMA aligned to the section alignment. If `STAGE*_BASE` is not aligned, the injected blob is shifted and literal pools break.

For `galaga`, the stages use UFS-only dead eMMC code:

| Stage | Base | Pivot site | Continuation |
|-------|------|------------|--------------|
| `stage1` | `0xFFFF00005077A8C0` | `bl platform_init` | Stage calls `platform_init()` |
| `stage2` | `0xFFFF00005077AE40` | `bl notify_enter_fastboot` | Stage calls `notify_enter_fastboot()` |
| `stage3` | `0xFFFF000050777820` | `bl dprintf` before boot Linux | Stage returns to the caller |
| `stage4` | `0xFFFF00005077AC00` | `bl` info header print | Stage prints the header and credit line |

`stage4` is optional and galaga-specific. It prints the credit line on the info screen. If you add `STAGE4_BASE` for another device, adapt `payload/stage4/stage4.c` first, because it currently rejects every device except `galaga`.

Keep a map of the cave ranges. On `galaga`, `stage1` and `stage4` share the dead `mmc_do_trim` cave: `stage1` is a 141-byte blob at `0xFFFF00005077A8C0`, `stage4` starts at `0xFFFF00005077AC00`, and the relocated boot menu string starts at `0xFFFF00005077ACA0`. Changing one range can silently overwrite another.

### Known failure: unaligned stage base

This was the actual crash during the first `galaga` payload build. `stage2` and `stage3` were placed 4 bytes below their aligned addresses (`...AE3C` and `...781C` instead of `...AE40` and `...7820`). The linker still emitted the blob from the aligned VMA, so the injector wrote every instruction 4 bytes early. The literal pool moved with it.

What it looked like:

- The device stopped at the boot logo and reset.
- The expdb or UART log showed a fault inside `printf`, not inside the injected stage.
- The bad literal read as `0xA9BF7BFDFFFF0000`: a function prologue (`stp x29, x30, [sp, #-16]!`) packed with the high half of an address, because the 64-bit load crossed two shifted instructions.

A fault in `printf` immediately after adding a payload is almost always a shifted literal pool, not a bad function address. Fix it by aligning the base in the device header to 16 bytes, rebuilding, and checking that the linked and injected addresses match. Do not work around it by editing the injector only.

### Strings and pointer patches

LK rodata is tightly packed. On `galaga`, the info header string ends at `0xFFFF0000507AA2CA`, where the next string begins, so the header cannot be extended in place. `stage4` embeds its own copy of the header and the credit line and passes those pointers to the print function.

- For a longer or new string, embed it in the stage. Do not overwrite the following rodata string.
- If a print site forms the string address with `adrp` and `add`, both instructions must point at the same address. Patch the pair, not one of them.
- Keep instruction patches the same length as the original. Data patches can differ, but the injector will move the following bytes if they do.
- When moving a string into a cave, add the terminator and keep the cave ranges clear of every stage.

### Create the device header

Create `payload/devices/<codename>.h` using the lowercase codename, with the stage bases and the bootloader function addresses:

```c
#pragma once

#define DEVICE_NAME "<Device name>"

#define STAGE1_BASE 0x...
#define STAGE2_BASE 0x...
#define STAGE3_BASE 0x...
// #define STAGE4_BASE 0x... // optional

#define PLATFORM_INIT_ADDR           0x...
#define NOTIFY_ENTER_FASTBOOT_ADDR   0x...
#define NOTIFY_BOOT_LINUX_ADDR       0x...

#define PRINTF_ADDR                  0x...
#define VIDEO_PRINTF_ADDR            0x...

#define FASTBOOT_OKAY_ADDR           0x...
#define FASTBOOT_FAIL_ADDR           0x...
#define FASTBOOT_INFO_ADDR           0x...
#define FASTBOOT_REGISTER_ADDR       0x...
#define FASTBOOT_PUBLISH_ADDR        0x...

#define PADDR_TO_KVADDR_ADDR         0x...
#define KERNEL_ASPACE_ADDR           0x...
```

See `payload/devices/galaga.h` for the galaga values and the optional custom fastboot and info screen defines.

Add the matching branch to `payload/common/device_config.h`. The define must be lowercase because the Makefile passes `-DDEVICE_$(DEVICE_LOWER)`:

```c
#elif DEVICE_<codename>
#include "../devices/<codename>.h"
```

### Register the stages

Add `PayloadStage` entries to the same `Device` in `injector/devices.py`:

```python
'stage1': PayloadStage(
    'stage1',
    0x<stage1 base>,
    0x<platform_init bl site>,
    description='Pre-platform initialization stage',
),
```

Repeat for `stage2` and `stage3`, and for `stage4` only when the header defines `STAGE4_BASE`. The first argument is the stage name, the second is the cave base, and the third is the address of the `bl` instruction to replace.

## 6. Build and verify

Build the payload and inject it:

```bash
./build.sh <codename>
```

The script uses `bin/<codename>.bin` by default and writes `<codename>-fenrir.bin`. It downloads the ARM toolchain if needed.

Do not compare the output size directly with the stock image. The `CertBypass.OVERRIDE` path can add bytes to the certificate block; on `galaga` the output is 80 bytes larger than stock.

List the configured stages without patching anything:

```bash
./inject.sh <codename> --list-stages
```

Build a patch image while you are still validating patterns:

```bash
python3 injector/inject.py <codename> bin/<codename>.bin -o <codename>-patch.bin
```

The injector skips payload stages when `payload/build/<codename>` is absent. If you already built the payload and want a patch image, run `make -C payload clean` first.

Check the injector output for each patch. `Pattern not found` means the pattern or partition filter is wrong. `Target address ... outside 'lk' partition bounds` means the stage base or pivot is wrong.

After a payload build, confirm the first instruction sits at the exact `STAGE*_BASE` value:

```bash
aarch64-none-elf-readelf -S payload/build/<codename>/stage1/payload.elf
aarch64-none-elf-objdump -d payload/build/<codename>/stage1/payload.elf | head -20
```

The `.text` address in `readelf` and the first disassembled instruction must both match the base in `payload/devices/<codename>.h`. If they differ at all, the base is not 16-byte aligned and the payload will crash.

Flash only after backing up the stock LK. `flash.sh` detects the active slot and flashes `lk_a` or `lk_b`:

```bash
./flash.sh <codename>-fenrir.bin
```

Then verify in this order:

- Patch mode boots normally.
- Add and test one payload stage at a time.
- `fastboot oem <command>` returns the expected response.
- The boot state and lock state patches survive a reboot.
- If you added a stage4 info line, it appears on the info screen.

Keep the stock LK image. If a bad flash prevents normal boot, you need it to restore the `lk` partition.

## 7. Troubleshooting

| Symptom | Likely cause |
|---------|--------------|
| Crash in `printf` just after adding a payload | Stage base is unaligned, so the literal pool is shifted. See the unaligned base section above |
| Crash at the boot logo with an otherwise correct base | Stages overlap, the pivot is not the first byte of the `bl`, or a function address is wrong |
| Boot loop after flashing | A patch hit the wrong site, or the payload does not call the original function |
| Info screen is blank, garbled, or crashes | Stage4 overlaps stage1, or the relocated menu string overlaps stage4 |
| `Pattern not found` | Wrong LK version, wrong partition, or pattern includes bytes that changed |
| Fastboot command missing | Stage2 pivot is wrong, or the handler was not registered |
| Device stays unlocked or orange | `force_green_state` or `spoof_lock_state` patch is incomplete |
| Certificate error | Wrong `CertBypass` mode, or a modified partition was not re-signed |
| Output is larger than the stock image | Normal for `CertBypass.OVERRIDE`; check boot behavior instead of size |

When a payload stage crashes, remove the payload stages and keep only the byte patches. Once patch mode boots, add one stage at a time. If the device still crashes with patch mode, the problem is in the byte patches, not in the payload.
