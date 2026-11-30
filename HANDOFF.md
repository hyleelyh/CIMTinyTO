# Session Handoff: Pillar 6.2 (Voice Keyword Spotting) — Stage 2 Multi-Board Co-Emulation Planning & Analysis

- **Date:** 2026-11-29 20:55
- **Machine Session:** Desktop PC (`juliusli`) [Antigravity 2.0 v44.9.1 Active].
- **Workstation Role on Desktop:** Primary bring-up platform (collocated with Korad supply, PYNQ-Z2, DE10-Lite, analyzer, STM32 B-U585I; Ryzen 5 9600X, 48 GB RAM).
- **Active Branch:** `main` (pushed with `[skip ci]`).
- **Active Phase:** **PILLAR 6.2 — STAGE 2: MULTI-BOARD HARDWARE CO-EMULATION (STM32 B-U585I + PYNQ-Z2 FPGA)**
- **Timeline Context:** Tiny Tapeout `ttsky26d` **PR #86 MERGED** (Commit `85b17b98`, $2\times 2$ tiles, all green; updated provisional shuttle mux address `76 *`). Shuttle closes end of November 2026; physical packaged silicon arrives ~June 2027.
- **Hardware Bench Status:** 
  - STM32 B-U585I-IOT02A Discovery Kit connected via USB-C (`CN8`), running calibrated firmware `kws_stm32u585.bin`, live on `/dev/ttyACM0` (115,200 baud).
  - PYNQ-Z2 FPGA board collocated on bench, ready for PMOD JA / CN4 SPI connection.
- **Status Summary & Session Achievements:**
  1. **Stage 1 (Standalone Acoustic Bring-Up on STM32) 100% Signed Off:**
     - 16-channel Mel-filterbank maps 1:1 onto $16\times 16$ SCIM core with 100% row utilization.
     - 96-Byte neural network (768 bits) in 1-bit bipolar weights $\{-1, +1\}$.
     - Interactive personal voice enrollment wizard (`scripts/enroll_user_voice.py`) validated on user's real voice.
     - Confirmed real-time spot of **"YES"**, **"NO"**, **"STOP"**, and **"GO"** with physical LED triggers (Green `LD7` / Red `LD6`).
     - **30/30 pytest tests PASS in 35.26s**.
     - Core ASIC RTL in `src/` remained **100% FROZEN & UNTOUCHED**.
  2. **Stage 2 (Multi-Board Hardware Co-Emulation) Architectural Blueprint Enacted:**
     - Authored comprehensive implementation plan in `docs/pillar6_2_stage2_multi_board_co_emulation_plan.md`.
     - Topology: STM32 B-U585I (PMOD CN4) $\leftrightarrow$ 6-pin 3.3V LVCMOS SPI $\leftrightarrow$ PYNQ-Z2 FPGA (PMOD JA) executing frozen `tt_um_scim_core.v`.
  3. **Deep IC & Physical Trade-Off Analysis Completed (Option A vs Option B):**
     - **Option A (24-Wire Parallel Bus) Physical Hazards:**
       - Inter-wire skew ($t_{\text{skew}} \approx 3\text{--}8\text{ ns}$ across flying wires vs setup/hold times $t_{\text{su}} / t_h$).
       - Simultaneous Switching Noise (SSN) / Ground Bounce ($V_{\text{bounce}} = L_{\text{gnd}} \frac{di}{dt} \approx 6\text{--}9\text{V}$ peak with 1 ground jumper).
       - STM32 port fragmentation & non-atomic multi-cycle GPIO writes across `GPIOB`, `GPIOC`, `GPIOF`, `GPIOG`.
       - Crosstalk and runt clock spikes ($M \frac{di}{dt}$) inducing double-clocking.
       - Floating CMOS inputs leading to crowbar/shoot-through DC shorts ($I_{\text{sc}} \approx 10\text{--}30\text{ mA}$).
     - **Option B (6-Wire Synchronous SPI Slave Bridge) Superiority:**
       - Only 1 data edge transitions at a time $\to >87\%$ reduction in ground bounce.
       - Tight return path via PMOD Pin 5 (GND) directly adjacent to Pin 4 (`SCK`).
       - Digital stabilization inside FPGA via 2-FF CDC synchronizer + edge detector (~10 lines of Verilog).
       - Oversampling rule: $f_{\text{SCK, max}} \le f_{\text{FPGA}} / 2.5 = 20\text{ MHz}$ at $50\text{ MHz}$ core clock.
       - System bus duty cycle analysis: $24.32\,\mu\text{s}$ total hardware compute + SPI transfer per $20\text{ ms}$ audio frame $\to$ **$0.12\%$ bus utilization ($99.88\%$ idle)**!
       - Direct 1:1 architectural match for Stage 3 (Pillar 7, packaged ASIC chip bring-up in June 2027).

---

## Next Steps for Next Session (Stage 2 Execution)
1. **Milestone 1:** Finalize PMOD CN4 $\leftrightarrow$ PMOD JA wiring pinout and bench setup instructions.
2. **Milestone 2:** Implement `fpga/pynq_z2/rtl/spi_to_tt_bridge.v` (2-FF CDC synchronizers, SPI slave state machine, deserializer to `tt_um_scim_core.v`) and synthesize bitstream in Vivado.
3. **Milestone 3:** Implement physical SPI3 hardware driver in `firmware/stm32_kws/scim_coprocessor.c` and run ping-pong 0 LSB loopback verification against `model/sim_scim.py`.
4. **Milestone 4:** Full live acoustic co-emulation: microphone streaming on STM32 $\to$ SPI $\to$ PYNQ-Z2 FPGA execution $\to$ readback $\to$ LED HUD.
