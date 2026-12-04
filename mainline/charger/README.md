# A40 charging (mainline)

`a40-charger` (OpenRC service, replaces `../tools/a40-chgwdt`) drives the S2MU106
charger (I2C 0x3d on 13840000.i2c). S-Boot leaves it at 500 mA input / 450 mA
fast charge / 4.35 V float, about 0.3 A into the battery from a computer port.

| Source | How it is recognised | Input | Charge |
|---|---|---|---|
| computer port | our USB gadget is `configured` (`/sys/class/udc/*/state`) | 900 mA | 1000 mA |
| wall charger | input present (CHG_STATUS0 CHGIN 3/5) for 5 s, no USB host | 1800 mA | 2100 mA |

- Input voltage regulation: while CHG_STATUS5 bit 3 (IVR) stays set, the input
  limit goes down 25 mA at a time to 300 mA, like Samsung's `reduce_input_current()`.
- The charger watchdog is fed every 30 s as before (`s2mu106_wdt_clear()`).
- Battery temperature: the thermistor on ADC channel 1 (Exynos ADC v3 at 0x120A0000,
  read through `/dev/mem`, stock `battery,temp_table_adc/data`), every 10 s, median of 3.
  Samsung's limits (stock DT) cap the charge current, with 2 °C hysteresis back to normal:

  | Battery | Charge |
  |---|---|
  | >= 50 °C | paused (charger in buck mode, resumes below 48 °C) |
  | >= 41 °C | 1050 mA (until below 39 °C) |
  | 15–41 °C | source default |
  | < 15 °C | 700 mA (until above 17 °C) |
  | < 5 °C | 300 mA (until above 7 °C) |
  | < 0 °C | paused (resumes above 2 °C) |

  The temperature also goes to `/sys/module/a40_s2mu106_fg/parameters/temp` (0.1 °C), so
  the battery reports TEMP and HEALTH (Overheat >= 50 °C, Cold < 0 °C) and the kernel
  makes a `battery` thermal zone. Only the normal band was seen on the phone (32 °C);
  the others were checked against a test sequence, not real heat or cold.
- Float voltage stays at S-Boot's 4.35 V (stock `battery,chg_float_voltage`).

Plasma's "plugged in" state: the fuel gauge module (`../s2mu106-fg`) also registers a
`usb` power supply (type USB) whose `online` is written by a40-charger to
`/sys/module/a40_s2mu106_fg/parameters/online` (charger input present). The battery
status uses it too: Charging / Not charging / Full while plugged in, Discharging
otherwise. Without it Plasma never showed the phone as charging.

Register formulas (Samsung `s2mu106_charger.c`): CHG_CTRL1 (0x19) input = code x 25 + 50
mA; CHG_CTRL7 (0x1f) charge = (code + 1) x 50 mA; CHG_CTRL5 (0x1d) float = code x 5 + 3900 mV.
Stock cable table (dtbo `cable-info`): USB 500/500, CDP 1500/1500, TA 1800/2100,
9 V AFC 1650/2400 (AFC needs MUIC negotiation, not done).

Tested: computer port (Mac) -> 900/1000, battery +0.58 A while in use. **Not tested
yet: a wall charger.**

## Not done

- USB-C current advertisement (CC Rp) and BC1.2 (MUIC) detection; AFC 9 V.
