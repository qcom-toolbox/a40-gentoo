# A40 NFC (Samsung S3NRN82 on mainline 7.4)

The Galaxy A40 (`SM-A405F`, `dtbo1` board rev) has a **Samsung S3NRN82** NCI
1.0 NFC controller (`0x27`) wired to `hsi2c_5` (`gpc2-2` SDA, `gpc2-3` SCL):

| Signal | Pin / Register | Notes |
|---|---|---|
| I2C SDA / SCL | `gpc2-2` / `gpc2-3` (`0x27`) | External 1.8 V pull-ups fed by `pvdd_en` |
| `pvdd_en` | `gpp6-4` | Active-high 1.8 V IO / pull-up rail |
| `firm` / `wake` | `gpp3-2` | `0` at boot = NCI firmware, `1` = bootloader; driven `1` after boot to wake S3NRN82 for I2C |
| `nfc_pd` | `gpp2-2` (func 2) | Hardware PD driven by PMU `0x11c8600c` bit 0 (`0` = ON, `1` = OFF) |
| `nfc_clk_req` | `gpp2-3` (func 2, pull-down) | Hardware clock request to PMU |
| `nfc_clk` | `gpq0-0` (func 2) | 26 MHz reference clock enabled by PMU `0x11c8600c` bit 31 |
| `irq` | `gpa1-0` (rising EINT) | Asserted high when an NCI/bootloader frame is ready |

## Pieces

- `driver/a40_nfc.c` (`a40_nfc.ko`): out-of-tree module for the running `7.4`
  kernel (no DT change / no `boot.img` reflash). Exposes `/dev/sec-nfc` with
  hardware IRQ waiting (`gpa1-0`), open-drain I2C on `gpc2-2`/`gpc2-3`, and
  automatic full power-off whenever the device is closed.
- `a40-nfcd` (and `/usr/local/bin/a40-nfc` symlink):
  - **Service** (`rootfs/etc/init.d/a40-nfcd`): HTTP JSON API on
    `http://127.0.0.1:8644` (`/status`, `/scan/start`, `/scan/stop`, `/clear`),
    auto-powers the NFC chip off after 20 s of inactivity.
  - **CLI**: `a40-nfc info` (controller/bootloader/NCI/FW versions) and
    `a40-nfc scan` (live terminal scanner).
  - Decodes NFC-A/B/F/V UID, ATQA/SAK, Type 2 (NTAG/Ultralight) and Type 4
    (ISO-DEP) NDEF records (URLs, text, MIME, smart posters), and public EMV
    PPSE contactless card labels. Triggers a 40 ms haptic pulse on tap.
- `app/main.qml` + `rootfs/usr/share/applications/a40-nfc.desktop`: Plasma
  Mobile NFC Reader app (`qml6`).

## Build and install

Build the kernel module on the build VM (matching the phone kernel's global
stack-protector ABI):

    make ARCH=arm64 LOCALVERSION=+ CONFIG_STACKPROTECTOR_PER_TASK=n \
        -C /root/linux M=$PWD/driver KBUILD_MODPOST_WARN=1 modules
    cp driver/a40_nfc.ko /lib/modules/$(uname -r)/extra/ && depmod

Add `a40_nfc` to `modules_7_4` in `/etc/conf.d/modules`, then run `./install.sh`
on the phone.
