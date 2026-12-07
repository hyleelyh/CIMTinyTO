# Pillar 6.2 — Stage 2 Review & Walkthrough Guide: FPGA Bridge RTL, CDC, and Physical Timing

> **Session Context:** Prepared on `juliusli-MSI` (Laptop study & review workstation) following `git pull` of commit `88eedc1` (Run 112: Stage 2 Multi-Board Hardware Co-Emulation Complete).  
> **Scope:** Captures the completed review of **Topic 1 (FPGA Bridge RTL, CDC Design & 10 MHz → 5 MHz Timing Analysis)** and provides a structured roadmap for reviewing **Topics 2–4** next session.

---

## 1. Topic 1 Reviewed: FPGA Bridge RTL & CDC Design

### 1.1 Two-Plane System Topology (`tt_scim_stage2_wrapper.v`)

The PYNQ-Z2 FPGA overlay separates a **real-time hardware data plane** from a **non-intrusive AXI4-Lite telemetry plane**:

```text
                    50 MHz PL Clock Domain (s_axi_aclk from Zynq PS7 FCLK_CLK0)
  ┌──────────────────────────────────────────────────────────────────────────────────┐
  │ tt_scim_stage2_wrapper.v                                                         │
  │                                                                                  │
  │  [STM32 CN4]           ┌─────────────────────────────────────┐                   │
  │  PMOD A (JA) ──(async)─▶ 2-FF/3-FF ASYNC_REG CDC Syncs       │                   │
  │  cs_n, mosi,           │         │                           │                   │
  │  sck, ext_rst_n        │         ▼                           │                   │
  │                        │  SPI Mode 0 FSM + Auto-Readout FSM  │──▶ PMOD B (8-bit  │
  │  miso, core_busy ◀─────│         │  (acc_cache[0:31])        │    snoop breakout)│
  │                        │         ▼                           │──▶ LED0..LED3     │
  │                        │  tt_um_scim_core.v (FROZEN ASIC)    │    (84 ms stretch)│
  │                        └───────────────────┬─────────────────┘                   │
  │                                            │ read-only counters & acc_cache      │
  │                                            ▼                                     │
  │                        AXI4-Lite Slave (0x00..0x18) ◀──▶ Zynq ARM PS7 / Jupyter  │
  └──────────────────────────────────────────────────────────────────────────────────┘
```

* **Zero CPU Bottleneck:** The STM32 communicates directly with the frozen `tt_um_scim_core.v` RTL in FPGA fabric without waking up the Zynq ARM Cortex-A9 PS7.
* **Non-Intrusive Observability:** `tt_scim_stage2_wrapper.v` exposes read-only AXI4-Lite telemetry registers (`0x00` `REG_MAGIC = 0x53433202`, `0x04` `STATUS`, `0x08` `WEIGHT_LOAD_CNT`, `0x0C` `COMPUTE_CNT`, `0x10` `SPI_FRAME_CNT`, `0x14` `LAST_ACC_0_1`, `0x18` `LAST_ACC_2_3`) for Jupyter verification without stalling the SPI bus.
* **Human-Visible LED Pulse Stretchers (`spi_to_tt_bridge.v` lines 362–391):** Because a 256-cycle SCIM compute completes in $\sim 5.12\,\mu\text{s}$ at $50\text{ MHz}$, 22-bit countdown timers (`22'h3F_FFFF / 50 MHz ≈ 84 ms`) stretch `cs_fall` and `pending_start` into visible blinks on `LED1` and `LED2`, while `heartbeat_cnt[24]` toggles `LED0` at $\approx 1.49\text{ Hz}$ to prove the $50\text{ MHz}$ PL clock is alive.

---

### 1.2 CDC & Metastability Hardening (`spi_to_tt_bridge.v` lines 71–94)

The STM32 ($160\text{ MHz}$ crystal) and PYNQ-Z2 ($50\text{ MHz}$ PLL) operate from independent oscillators; their edges drift continuously across every possible phase relationship.

```verilog
(* ASYNC_REG = "TRUE" *) reg [2:0] sck_sync;
(* ASYNC_REG = "TRUE" *) reg [2:0] cs_sync;
(* ASYNC_REG = "TRUE" *) reg [1:0] mosi_sync;
(* ASYNC_REG = "TRUE" *) reg [1:0] ext_rst_sync;
```

1. **Why 3 FFs for `sck_sync` / `cs_sync` vs. 2 FFs for `mosi_sync` / `ext_rst_sync`:**
   * Stages `[0]` and `[1]` form the **2-FF metastability synchronizer** (`[0]` captures the async input and may go metastable; `[1]` samples it $20\text{ ns}$ later after resolution).
   * Stage `[2]` stores the previous synchronized state for **clean edge detection** (`sck_rise = sck_sync[1] && !sck_sync[2]`, `cs_fall = !cs_sync[1] && cs_sync[2]`). Comparing `[0]` against `[1]` directly would inject metastability into combinational logic.
   * `mosi_sync` and `ext_rst_sync` only need synchronized levels (`[1]`), keeping `mosi_sync[1]` phase-aligned with `sck_sync[1]`.
2. **Role of `(* ASYNC_REG = "TRUE" *)`:**
   * Prevents Vivado from packing shift chains into an `SRL16` shift-register LUT and forces FF0/FF1 placement into the **same CLB slice**, minimizing routing delay and maximizing $t_{\text{resolve}}$ in:
     $$\text{MTBF} = \frac{e^{t_{\text{resolve}} / \tau}}{T_0 \cdot f_{\text{clk}} \cdot f_{\text{data}}}$$
3. **Synchronous External Reset (`core_rst_n = rst_n & ext_rst_sync[1]`):**
   * Synchronizing `ext_rst_n_i` (STM32 `PG7`) before feeding `tt_um_scim_core` and the bridge reset logic avoids reset-recovery metastability across all 1,675 registers, while `ext_rst_sync` itself resets only on `rst_n` to prevent self-reset lockup.
4. **Input Pin Hygiene & STA Constraints (`pynq_z2_stage2.xdc`):**
   * Internal `PULLUP` on active-low `spi_cs_n` / `ext_rst_n` and `PULLDOWN` on `spi_sck` / `spi_mosi` prevent floating CMOS inputs (crowbar current / phantom SPI clocks) when jumpers are unplugged.
   * `set_false_path` on the async PMOD inputs/outputs prevents Vivado STA from analyzing impossible synchronous paths against the unrelated $50\text{ MHz}$ PL clock.

---

### 1.3 Why `10 MHz` Failed Intermittently on Silicon and `5.0 MHz` Fixed It

In `spi_to_tt_bridge.v` (lines 231–297), `miso_shift` updates on synced **`sck_rise`** rather than `sck_fall` or raw `negedge spi_sck_i`:
* Waiting for `sck_fall` ($+0.5\,T_{\text{SCK}}$) plus 3 FPGA clock cycles would push `MISO` past the next rising edge.
* Updating on synced `sck_rise` turns the $40\text{–}60\text{ ns}$ CDC latency into a **built-in hold margin** after rising edge $k$, while maximizing setup time before rising edge $k+1$.

Tracing the **worst-case round-trip delay** from STM32 `SCK` rising edge $k$ until the updated `MISO` bit is stable at STM32 `PE14` for rising edge $k+1$:

```text
STM32 SCK edge k  (t = 0)
  ├── +8–12 ns : STM32 PE13 (MEDIUM slew) -> 15 cm jumper -> PYNQ 200 Ω (R4) + pin cap -> IBUF
  ├── +0–20 ns : Wait for next 50 MHz posedge -> sck_sync[0] captures 1   (worst case: +20 ns)
  ├── +20 ns   : Next 50 MHz posedge         -> sck_sync[1] captures 1   (sck_rise asserts)
  ├── +20 ns   : Next 50 MHz posedge         -> miso_shift updates!      (3rd FPGA cycle)
  ├── +15–20 ns: Zynq OBUF (Y16) -> PYNQ 200 Ω (R3) -> 15 cm jumper -> B-U585I PH13 mux -> PE14
  └── +8 ns    : STM32 SPI1 MISO input setup time (t_su)
  ─────────────────────────────────────────────────────────────────────────────────────────────
  TOTAL WORST-CASE ROUND-TRIP  t_RT,max ≈ 91–100 ns
```

* **Why `iverilog` simulation passed at 10 MHz ($T_{\text{SCK}} = 100\text{ ns}$):** Simulation has $0\text{ ns}$ wire/IBUF/OBUF/mux/RC delays ($t_{\text{RT,sim}} \in [40, 60]\text{ ns} \ll 100\text{ ns}$).
* **Why real hardware failed intermittently at 10 MHz:** Real physical RC + PCB + 3-cycle FPGA latency hits $\approx 91\text{–}100\text{ ns}$, colliding with the $100\text{ ns}$ bit period whenever the drifting crystal phases hit the $+20\text{ ns}$ sampling corner.
* **Why 5.0 MHz (`SPI_BAUDRATEPRESCALER_32`, $T_{\text{SCK}} = 200\text{ ns}$) resolved it cleanly:**
  $$t_{\text{setup margin}} = 200\text{ ns} - t_{\text{RT,max}} \ge 100\text{ ns}, \qquad t_{\text{hold margin}} \ge 50\text{ ns}$$
  Result: **100/100 parity vectors (1,600/1,600 accumulators)** and **390/390 KWS tiles (6,240/6,240 accumulators) at 0 LSB error**.

**Trade-off options if 20+ MHz SPI were required later:**
1. Raise the PL oversampling clock to $100\text{ MHz}$ (cuts the 3-cycle FPGA delay from $60\text{ ns}$ to $30\text{ ns}$).
2. Implement a dual-clock SPI slave directly clocked by `SCK` (with byte-level CDC handshake), which requires a clock-capable (`MRCC`/`SRCC`) pin and controlled-impedance PCB traces rather than flying DuPont jumpers.

---

### 1.4 Bridge-to-Frozen-ASIC Guardrails (`spi_to_tt_bridge.v` lines 212–355)

1. **Single-Cycle Pulse Discipline (lines 213–215):** `core_w_shift_en`, `core_wr_act`, and `core_ctrl_strobe` default to `1'b0` every clock cycle so the frozen ASIC core sees exact 1-cycle strobes in the $50\text{ MHz}$ domain.
2. **Deferred `pending_start` & Hole #4 Mutex (lines 275–278, 302–307):** After byte 16 pulses `core_wr_act` to write `act_regs[15]`, `pending_start` defers `core_ctrl_strobe` (`start=1`) by one $50\text{ MHz}$ cycle so `wr_act` and `ctrl_strobe` never overlap. `bridge_busy` (line 144) includes `pending_start`, eliminating any 1-cycle false-idle glitch on `core_busy_o`.
3. **Zero-Wait Auto-Readout Cache (lines 309–355):** Upon `core_done`, the FSM cycles `RD_SET_ADDR` → `RD_WAIT_MUX` → `RD_SAMPLE` 32 times ($96\text{ cycles} = 1.92\,\mu\text{s}$) to copy all 16 signed 13-bit accumulators into `acc_cache[0:31]` before dropping `core_busy_o`. `RD_WAIT_MUX` gives `tt_um_scim_core` one registered cycle for its output mux to settle, preventing off-by-one byte shifts during `CMD 0x03` burst reads.

### 1.5 Code Review Note (`tt_scim_stage2_wrapper.v` line 112)
* The AXI4-Lite write channel waits for `s_axi_awvalid && s_axi_wvalid` simultaneously before asserting `s_axi_awready` and `s_axi_wready`. This works reliably with Xilinx's Zynq GP0 AXI Interconnect (and writes are no-op telemetry acks), though a general-purpose AXI4-Lite slave should accept `AW` and `W` independently to avoid deadlocking masters that wait for `awready` before driving `wvalid`.

---

## 2. Study Checklist for Next Review Session

The remaining three topics are queued for detailed walkthrough:

1. **Topic 2 — Vivado Timing & Resource Reports:**
   * [timing_summary_stage2.rpt](file:///home/juliusli/Documents/AntiG/CIMTinyTO/fpga/pynq_z2/overlay/timing_summary_stage2.rpt) (`WNS = +6.192 ns`, `WHS = +0.106 ns`, 0/4,665 failing endpoints)
   * [utilization_stage2.rpt](file:///home/juliusli/Documents/AntiG/CIMTinyTO/fpga/pynq_z2/overlay/utilization_stage2.rpt) (1,845 Slice LUTs / 3.47%, 1,675 Slice Registers / 1.57%, 18 Bonded IOBs)
   * [build_overlay_stage2.tcl](file:///home/juliusli/Documents/AntiG/CIMTinyTO/fpga/pynq_z2/scripts/build_overlay_stage2.tcl)
2. **Topic 3 — STM32 Firmware & `SPI1` Driver:**
   * [scim_hw_spi1.c](file:///home/juliusli/Documents/AntiG/CIMTinyTO/firmware/stm32_kws/scim_hw_spi1.c) & [scim_hw_spi1.h](file:///home/juliusli/Documents/AntiG/CIMTinyTO/firmware/stm32_kws/scim_hw_spi1.h) (`VDDIO2`, `PH13`, `GPIO_SPEED_FREQ_MEDIUM`, `SPI_BAUDRATEPRESCALER_32`)
   * [scim_coprocessor.c](file:///home/juliusli/Documents/AntiG/CIMTinyTO/firmware/stm32_kws/scim_coprocessor.c) & [scim_coprocessor.h](file:///home/juliusli/Documents/AntiG/CIMTinyTO/firmware/stm32_kws/scim_coprocessor.h) (`SCIM_BACKEND_FPGA_SPI`, weight transpose packing, boot auto-detect)
   * [main.c](file:///home/juliusli/Documents/AntiG/CIMTinyTO/firmware/stm32_kws/main.c) (UART `ORE` sticky flag fix & `s_quiet_mode` fast-path)
3. **Topic 4 — Live Bench Observation & Next Pillar Decision:**
   * Root cause of weaker `"GO"` / `"NO"` live margins (global average pooling diluting 30 ms `/g/` vs. `/n/` stop/nasal onset + shared `/oʊ/` vowel + 96-byte model capacity)
   * **Decision Gate:** Option A (**3-Segment Begin/Middle/End Temporal Pyramid Pooling** upgrade on frozen FPGA gates, +64 bytes weights, +200 µs compute) vs. Option B (**Sign off Pillar 6.2 and open a fresh chat session for Pillar 6.3 Motor Vibration Anomaly Detection**).
