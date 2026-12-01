# Session Handoff: Pillar 6.2 (Voice Keyword Spotting) — Stage 2 Schematic-Verified Co-Emulation Plan

- **Date:** 2026-11-30 21:06
- **Machine Session:** Desktop PC (`juliusli`) [Antigravity 2.0 Active].
- **Workstation Role on Desktop:** Primary bring-up platform (collocated with Korad supply, PYNQ-Z2, DE10-Lite, analyzer, STM32 B-U585I; Ryzen 5 9600X, 48 GB RAM).
- **Active Branch:** `main` (pushed with `[skip ci]`).
- **Active Phase:** **PILLAR 6.2 — STAGE 2: MULTI-BOARD HARDWARE CO-EMULATION (STM32 B-U585I + PYNQ-Z2 FPGA)**
- **Timeline Context:** Tiny Tapeout `ttsky26d` **PR #86 MERGED** (Commit `85b17b98`, $2\times 2$ tiles, all green; updated provisional shuttle mux address `76 *`). Physical packaged silicon arrives ~June 2027 (Stage 3 / Pillar 7).
- **Hardware Bench Status:**
  - STM32 B-U585I-IOT02A Discovery Kit running calibrated Stage 1 firmware (`kws_stm32u585.bin`) on `/dev/ttyACM0` (115,200 baud).
  - PYNQ-Z2 FPGA board collocated on bench; **no wires connected yet** (awaiting Stage 2 plan approval & standalone CN4 loopback check first).
- **Status Summary & Session Achievements:**
  1. **Stage 1 (Standalone Acoustic Bring-Up on STM32):** ✅ 100% Complete & Signed Off (live voice spotting of "YES", "NO", "STOP", "GO", 30/30 pytest passing, `src/tt_um_scim_core.v` 100% frozen).
  2. **Official Board Manual & Schematic Pinout Audit Completed (`docs/pillar6_2_stage2_multi_board_co_emulation_plan.md`):**
     - Audited `FeasibilityStudy/um2839-discovery-kit-for-iot-node-with-stm32u5-series-stmicroelectronics.pdf` (UM2839 Rev 4), `FeasibilityStudy/pynqz2_user_manual_v1_0.pdf`, and `FeasibilityStudy/TUL_PYNQ_Schematic_R12.pdf`.
     - **Corrected STM32 CN4 Pmod Pins to `SPI1` (UM2839 Table 27, `PH13 = LOW`):**
       - Pin 1: `PA4` (`CS_N`) $\leftrightarrow$ PYNQ PMOD A Pin 1 (`Y18`, $200\,\Omega$)
       - Pin 2: `PE15` (`SPI1_MOSI`, `GPIO_AF5_SPI1`) $\leftrightarrow$ PYNQ PMOD A Pin 2 (`Y19`, $200\,\Omega$)
       - Pin 3: `PE14` (`SPI1_MISO`, `GPIO_AF5_SPI1`) $\leftrightarrow$ PYNQ PMOD A Pin 3 (`Y16`, $200\,\Omega$)
       - Pin 4: `PE13` (`SPI1_SCK`, `GPIO_AF5_SPI1`, shares `LD2`) $\leftrightarrow$ PYNQ PMOD A Pin 4 (`Y17`, $200\,\Omega$)
       - Pin 5: `GND` $\leftrightarrow$ PYNQ PMOD A Pin 5 (`GND`)
       - Pin 6 & 12: `3V3` (**STRICTLY UNCONNECTED!**)
       - Pin 7: `PE4` (`BUSY_DONE`) $\leftrightarrow$ PYNQ PMOD A Pin 7 (`U18`, $200\,\Omega$)
       - Pin 8: `PG7` (`RST_N`, **requires `HAL_PWREx_EnableVddIO2()`!**) $\leftrightarrow$ PYNQ PMOD A Pin 8 (`U19`, $200\,\Omega$)
     - **Connector Safety Catch:** Both `CN4` and `PMOD A` are **female** 2×6 right-angle sockets; NEVER use a straight 12-pin ribbon cable (mirrors Pin 1 $\leftrightarrow$ Pin 6 `3V3`). Use **7 individual male-to-male DuPont jumpers** only.
     - **PMOD B (`JB`) Snooping Pins Verified (Sheet 11):** `W14, Y14, T11, T10, V16, W16, V12, W13`.
  3. **Full 3-Layer Timing & Amortization Verified:**
     - Full 3-layer KWS inference including all 3 weight loads ($39.6\,\mu\text{s}$ total weight shift) takes **$1.67\text{ ms}$ @ 20 MHz SPI** ($3.01\text{ ms}$ @ 10 MHz SPI) vs. $96\text{ ms}$ audio hop ($1.7\%$ bus utilization).
  4. **5-Gate Zero-Mistake STM32 Bring-Up Protocol Established:**
     - Mandatory standalone **1-wire CN4 Pin 2 (`MOSI`) $\leftrightarrow$ Pin 3 (`MISO`) loopback test** + `PA4`/`PG7` voltage verification BEFORE connecting any wires to PYNQ-Z2.

---

## Next Steps for Next Session (Stage 2 Approval & Execution)
1. User revisits and approves `docs/pillar6_2_stage2_multi_board_co_emulation_plan.md` (and confirms male-to-male jumper availability, 10 MHz initial SPI clock, and PYNQ bitstream loading mode).
2. **Milestone 1:** Safe standalone STM32 `CN4` 1-wire SPI1 loopback verification + multimeter check, followed by 7-wire PMOD hookup.
3. **Milestone 2:** Implement `fpga/pynq_z2/rtl/spi_to_tt_bridge.v` (2-FF CDC synchronizers + SPI Mode 0 slave $\to$ frozen `tt_um_scim_core.v`), create schematic-verified `pynq_z2_stage2.xdc`, and synthesize bitstream.
4. **Milestone 3:** Implement hardware `SPI1` driver in `firmware/stm32_kws/scim_coprocessor.c` and run bit-exact 0 LSB FPGA loopback regression against `model/sim_scim.py`.
5. **Milestone 4:** End-to-end live voice co-emulation on physical FPGA gates + PMOD B logic analyzer waveform snooping.
