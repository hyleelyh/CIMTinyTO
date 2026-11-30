# Pillar 6.2 — STAGE 2 Implementation Plan: Multi-Board Hardware Co-Emulation (STM32 B-U585I + PYNQ-Z2 FPGA)

## Executive Summary & Educational Purpose

In **STAGE 1**, we achieved standalone acoustic bring-up on the **STM32 B-U585I-IOT02A Discovery Kit**:
- Captured acoustic audio using the on-board dual **MP23DB01HP digital MEMS microphones**.
- Filtered and decimated the 2.048 MHz PDM bitstream via the hardware **MDF1 $\text{Sinc}^5$ decimator** into 16 kHz 16-bit PCM via autonomous DMA.
- Extracted 16-channel Mel-filterbank spectrograms ($16 \times 32$) using CMSIS-DSP.
- Emulated the 96-byte SCIM neural network in software C code on the ARM Cortex-M33 CPU.

Now, we advance to **STAGE 2: Multi-Board Hardware Co-Emulation**:
Instead of computing neural network dot products in CPU software, the STM32 will transmit acoustic feature vectors over a **physical 3.3V digital bus (PMOD / SPI)** to the **PYNQ-Z2 FPGA (Xilinx Zynq-7020)**. The FPGA fabric executes the exact, frozen **`tt_um_scim_core.v` Verilog RTL** (Galois LFSR SNG arrays, XNOR PE array, and Wallace tree accumulators), streaming the 13-bit signed accumulator results back across the bus to the STM32 in real time.

```
┌────────────────────────────────────────────────────────────────────────────────────────────────────────┐
│ STAGE 2 MULTI-BOARD TOPOLOGY: PHYSICAL DIGITAL BUS & HARDWARE CO-EMULATION                             │
│                                                                                                        │
│  [STM32 B-U585I-IOT02A Board]                        [PYNQ-Z2 FPGA Board (Zynq-7020)]                  │
│  ┌───────────────────────────┐                       ┌──────────────────────────────────────────────┐  │
│  │ Dual MEMS Mics (MP23DB01) │                       │ 50 MHz Master Clock Domain                   │  │
│  │ MDF1 Sinc5 Decimator      │                       │                                              │  │
│  │ DMA Ring Buffer (16 kHz)  │    PMOD Ribbon Cable  │  ┌────────────────────────────────────────┐  │  │
│  │ CMSIS-DSP 16-Mel Engine   │       or Jumpers      │  │ 2-FF CDC Synchronizers & SPI Bridge    │  │  │
│  │                           │   (3.3V LVCMOS SPI)   │  └──────────────────┬─────────────────────┘  │  │
│  │ STM32 SPI Master (SPI3)   │──────────────────────▶│                     ▼                        │  │
│  │ PB5 (MOSI) / PG9 (SCK)    │                       │  ┌────────────────────────────────────────┐  │  │
│  │ PB13 (CS_N) / PC9 (RST_N) │                       │  │ tt_um_scim_core.v (Frozen Verilog RTL) │  │  │
│  │                           │◀──────────────────────│  │ • 16x16 Bipolar Stationary Weights     │  │  │
│  │ Telemetry HUD & LED Logic │    PB4 (MISO) / PF5   │  │ • 16-Ch Galois LFSR SNG Banks          │  │  │
│  │ (Green LD7 / Red LD6)     │     (BUSY / DONE)     │  │ • XNOR PE Array & Wallace Trees        │  │  │
│  └───────────────────────────┘                       │  └────────────────────────────────────────┘  │  │
│                                                      └──────────────────────────────────────────────┘  │
└────────────────────────────────────────────────────────────────────────────────────────────────────────┘
```

This stage bridges the critical gap between standalone software simulation and physical post-silicon tapeout (STAGE 3, Pillar 7 in June 2027), validating board-to-board signal integrity, clock domain crossing (CDC), and physical RTL gate timing on real silicon.

---

## 1. Conceptual Foundations & IC Fundamentals ("The Why")

### 1.1 Board-to-Board Digital Interconnect Physics & Transmission Lines
When transmitting high-speed digital signals across physical PCBs and jumper cables, a copper wire is no longer an idealized zero-resistance node:
* **Trace & Wire Parasitics:** Standard jumper wires exhibit parasitic inductance of $L \approx 1\text{ nH/mm}$ and capacitance of $C \approx 1\text{ pF/cm}$. A $15\text{ cm}$ jumper wire introduces $\approx 150\text{ nH}$ of inductance.
* **Ground Bounce ($V_{\text{bounce}} = L_{\text{gnd}} \frac{di}{dt}$):** When multiple digital output drivers switch simultaneously (e.g., 8-bit bus transitions or high-speed SPI edges with $2\text{--}5\text{ ns}$ rise times), transient return currents rushing through inductive ground connections create ground voltage fluctuations. This can cause false clock edges or bit corruption.
* **Return Path & Ground Bonding:** A dedicated, low-impedance ground return wire **must** run directly adjacent to the high-speed clock (`SCK`) and data lines (`MOSI`, `MISO`) to minimize loop inductance and eliminate electromagnetic interference (EMI).

### 1.2 Clock Domain Crossing (CDC) & Metastability on Physical Silicon
The STM32 and the PYNQ-Z2 FPGA run from **completely independent crystal oscillators**:
* The STM32 operates at $160\text{ MHz}$ core clock, generating an SPI clock at $10\text{--}20\text{ MHz}$.
* The PYNQ-Z2 FPGA fabric operates at an internal core clock of $50\text{ MHz}$ (or $100\text{ MHz}$).

Because the phase relationship between the two boards drifts continuously, external SPI control lines (`SCK`, `CS_N`, `MOSI`) are **asynchronous** to the FPGA's internal $50\text{ MHz}$ clock domain:
* **The Setup/Hold Hazard:** If an external input transitions within the setup ($t_{\text{su}}$) or hold ($t_h$) timing window of an FPGA flip-flop, the flip-flop's internal bistable feedback circuit enters a **metastable state**—neither logic $0$ nor logic $1$.
* **Mean Time Between Failures (MTBF):**
  $$\text{MTBF} = \frac{e^{t_{\text{resolve}} / \tau}}{T_0 \cdot f_{\text{clk}} \cdot f_{\text{data}}}$$
  Feeding an unsynchronized external signal directly into state machine logic causes non-deterministic glitches, corrupted weight shift registers, and erratic computation.
* **Silicon Guardrail (2-Stage Synchronizer):** Every asynchronous external input line entering the FPGA (`spi_cs_n`, `spi_sck`, `spi_mosi`, `rst_n`) must pass through a dedicated **two-stage D flip-flop (2-FF) synchronizer** clocked on the internal $50\text{ MHz}$ domain. The first flip-flop captures the edge and may enter metastability; during the full $20\text{ ns}$ clock period ($t_{\text{resolve}}$), the signal resolves to a stable logic state before the second flip-flop samples it.

### 1.3 Electrical Voltage Compatibility & Logic Levels
* **STM32 B-U585I-IOT02A I/O Level:** Safe **$+3.3\text{V}$ LVCMOS** across all GPIOs, PMOD (CN4), and STMod+ connectors.
* **PYNQ-Z2 FPGA I/O Level:** Safe **$+3.3\text{V}$ LVCMOS** across Bank 34 and Bank 35 (PMOD A and PMOD B headers).
* **Silicon Safety Verdict:** The signaling voltages match identically ($V_{OH} \approx 3.3\text{V}$, $V_{OL} \approx 0.0\text{V}$, $V_{IH} \ge 2.0\text{V}$, $V_{IL} \le 0.8\text{V}$). No level shifters or voltage divider resistors are needed. Direct connection is 100% electrically safe.

### 1.4 Architectural Trade-Off Analysis

| Interconnect Architecture | Wire Count | Max Throughput | Hardware Complexity | Failure Mode & Silicon Reality |
| :--- | :---: | :---: | :---: | :--- |
| **Option A: Full Parallel Tiny Tapeout Bus (Direct GPIO)** | 24 pins (2 full PMODs) | 50 MB/s (1 cycle/byte) | Low (direct pin mapping) | **High Risk:** 24 jumper wires create massive skew between bits; ground bounce from 8 simultaneous switching pins; high GPIO pin consumption. |
| **Option B: Synchronous SPI Slave Bridge IP (Recommended)** | **6 pins** (1 PMOD row) | 2.5 MB/s (@ 20 MHz SPI) | Medium (verilog SPI deserializer) | **Optimal:** Exact emulation of final Stage 3 ASIC carrier board; minimal wiring (6 wires); clean CDC; low EMI. |
| **Option C: UART Telemetry Bridge** | 3 pins (TX, RX, GND) | 0.1 MB/s (@ 1 Mbps) | Low | **Too Slow:** 16-channel spectrogram frames transfer too slowly, introducing 50+ ms inference lag. |

**Selected Approach:** **Option B (Synchronous SPI Slave Bridge IP)**. It mirrors the exact interface of the Tiny Tapeout carrier board we will use in Stage 3 (Pillar 7), while using only 6 reliable jumper wires.

---

## 2. Microarchitecture & Pinout Protocol Specification

### 2.1 Physical Wiring & Pin Mapping Table

The connection interfaces the STM32 **PMOD Connector (CN4)** to the PYNQ-Z2 **PMOD A Header (`JA`)**:

```
        STM32 B-U585I (CN4 Header)               PYNQ-Z2 FPGA (PMOD A / Header JA)
      ┌─────────────────────────────┐         ┌─────────────────────────────────┐
Pin 1 │ PB13 (SPI_CS_N)             │────────▶│ Pin 1 (Y18) - spi_cs_n          │
Pin 2 │ PB5  (SPI3_MOSI)            │────────▶│ Pin 2 (Y19) - spi_mosi          │
Pin 3 │ PB4  (SPI3_MISO)            │◀────────│ Pin 3 (Y16) - spi_miso          │
Pin 4 │ PG9  (SPI3_SCK)             │────────▶│ Pin 4 (Y17) - spi_sck           │
Pin 5 │ GND (Common Digital Ground) │═════════│ Pin 5 (GND) - Common Ground     │
Pin 6 │ VCC 3.3V (Optional Sense)   │- - - - -│ Pin 6 (VCC) - (Unconnected)*    │
Pin 7 │ PF5  (BUSY / DONE Status)   │◀────────│ Pin 7 (U18) - core_busy_done     │
Pin 8 │ PC9  (Hardware RST_N)       │────────▶│ Pin 8 (U19) - core_rst_n        │
      └─────────────────────────────┘         └─────────────────────────────────┘
```

> [!CAUTION]
> **Power Isolation Rule (`*`):**
> Both the STM32 and the PYNQ-Z2 are independently powered via USB from the workstation host. Pin 6 (3.3V) **must NOT be tied together** to prevent cross-regulation currents between the two board power supplies. **Only the Ground line (Pin 5) must be solidly tied** to establish a common digital reference plane.

### 2.2 Board Pinout Cross-Reference

| Function | STM32 Pin | STM32 Alternate Function | PYNQ-Z2 Pin | Zynq-7020 Package Ball | Direction (STM32 Ref) | Electrical Spec |
| :--- | :--- | :--- | :--- | :--- | :---: | :---: |
| **SPI Chip Select** | `PB13` | GPIO Output (Software CS) | PMOD A Pin 1 | `Y18` (Bank 34) | Output $\to$ Input | 3.3V LVCMOS |
| **SPI Data Out (MOSI)** | `PB5` | `AF6` (`SPI3_MOSI`) | PMOD A Pin 2 | `Y19` (Bank 34) | Output $\to$ Input | 3.3V LVCMOS |
| **SPI Data In (MISO)** | `PB4` | `AF6` (`SPI3_MISO`) | PMOD A Pin 3 | `Y16` (Bank 34) | Input $\leftarrow$ Output | 3.3V LVCMOS |
| **SPI Serial Clock** | `PG9` | `AF6` (`SPI3_SCK`) | PMOD A Pin 4 | `Y17` (Bank 34) | Output $\to$ Input | 3.3V LVCMOS |
| **Common Ground** | `GND` | Ground Plane | PMOD A Pin 5 | `GND` | Reference | $0.0\text{V}$ |
| **Hardware Ready/Busy** | `PF5` | GPIO Input (STMOD+.2_INT) | PMOD A Pin 7 | `U18` (Bank 34) | Input $\leftarrow$ Output | 3.3V LVCMOS |
| **Hardware Reset** | `PC9` | GPIO Output (STMOD+.2_TIM) | PMOD A Pin 8 | `U19` (Bank 34) | Output $\to$ Input | 3.3V LVCMOS |

*(Note: On STM32 B-U585I, GPIO `PH13` must be driven LOW at power-up to set the on-board analog multiplexer to route SPI3 signals to PMOD CN4).*

---

### 2.3 SPI Protocol & Transaction Framing

The communication protocol utilizes **SPI Mode 0** ($\text{CPOL}=0, \text{CPHA}=0$):
* `SCK` idles LOW.
* Data is driven on falling edges of `SCK` and captured on rising edges.
* Transactions are framed by active-low `CS_N`.

```
Transaction 1: LOAD WEIGHTS (Once per layer)
CS_N  : ──┐                                                                              ┌──
SCK   : ──┴──[ 8 Clocks ]──[ 8 Clocks ]── ... ──[ 8 Clocks ]── ... ──[ 8 Clocks ]────────┴──
MOSI  :      [ CMD 0x01 ]  [ Byte 0 (W0) ] ...   [ Byte 31 (W31) ]    (Total 33 Bytes)
MISO  :      [   0x00   ]  [   0x00      ] ...   [     0x00      ]
(Bridge decodes CMD 0x01, then shifts 256 bits into tt_um_scim_core.v w_din via w_shift_en)

Transaction 2: COMPUTE FRAME (Per temporal time frame, 32 times per utterance)
CS_N  : ──┐                                                                              ┌──
SCK   : ──┴──[ 8 Clocks ]──[ 8 Clocks ]── ... ──[ 8 Clocks ]─────────────────────────────┴──
MOSI  :      [ CMD 0x02 ]  [ Act Ch 0 ]   ...   [ Act Ch 15 ]         (Total 17 Bytes)
MISO  :      [   0x00   ]  [   0x00   ]   ...   [   0x00    ]
(Bridge writes 16 bytes into ui_in[7:0] with wr_act, then pulses ctrl_strobe to start 256-cycle compute)

Transaction 3: READ ACCUMULATOR RESULTS (Immediately follows compute or on BUSY falling edge)
CS_N  : ──┐                                                                              ┌──
SCK   : ──┴──[ 8 Clocks ]──[ 8 Clocks ]──[ 8 Clocks ]── ... ──[ 8 Clocks ]───────────────┴──
MOSI  :      [ CMD 0x03 ]  [   0x00   ]  [   0x00   ]  ...   [   0x00   ] (Total 33 Bytes)
MISO  :      [  STATUS  ]  [ Y0_HIGH  ]  [  Y0_LOW  ]  ...   [ Y15_LOW  ] (16 signed 13-bit Y)
```

---

## 3. Bite-Sized Milestone Roadmap

We break the STAGE 2 implementation into **4 paced, verifiable milestones**:

```
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ STAGE 2 MILESTONE ROADMAP                                                              │
│                                                                                        │
│  Milestone 1: Physical Interconnect & Electrical Protocol Definition                   │
│  [Pinout confirmation, PMOD jumper hookup, signal integrity & ground bonding checks]   │
│                                           │                                            │
│                                           ▼                                            │
│  Milestone 2: PYNQ-Z2 FPGA Co-Emulation Bridge RTL & Overlay                           │
│  [`spi_to_tt_bridge.v`, 2-FF CDC synchronizers, Vivado XDC constraints & bitstream]    │
│                                           │                                            │
│                                           ▼                                            │
│  Milestone 3: STM32 Hardware SPI Coprocessor Driver & Loopback Diagnostic              │
│  [`scim_coprocessor.c` hardware driver, SPI3 init, 0 LSB golden parity verification]   │
│                                           │                                            │
│                                           ▼                                            │
│  Milestone 4: End-to-End Live Voice Co-Emulation Demo & Waveform Snooping              │
│  [Live MEMS mics ──▶ SPI ──▶ FPGA Verilog RTL ──▶ STM32 LEDs, latency & logic sniff]   │
└────────────────────────────────────────────────────────────────────────────────────────┘
```

---

### Milestone 1: Physical Interconnect & Electrical Protocol Definition
* **What is being built:**
  - Complete pinout assignment mapping between STM32 PMOD CN4 and PYNQ-Z2 PMOD JA.
  - Step-by-step physical jumper hookup guide with color-coded signal routing and safety checks.
  - Microsecond-level protocol timing specifications for SPI Mode 0 at $10\text{--}20\text{ MHz}$.
* **What you will learn:**
  - Board-to-board high-speed signal integrity, parasitic loop inductance, ground bounce prevention, and why floating inputs cause CMOS latch-up.
* **Verification Criteria:**
  - Multimeter continuity check between GND planes ($< 0.5\,\Omega$).
  - Zero voltage conflicts ($3.3\text{V}$ confirmed on both sides).

---

### Milestone 2: PYNQ-Z2 FPGA Co-Emulation Bridge RTL & Vivado Overlay
* **What is being built:**
  - `fpga/pynq_z2/rtl/spi_to_tt_bridge.v`: Lightweight SPI slave controller with 2-FF CDC synchronizers on `sck`, `cs_n`, and `mosi`.
  - Interfaces directly to frozen `src/tt_um_scim_core.v` pins (`ui_in`, `uo_out`, `uio_in`, `clk`, `rst_n`).
  - Constrained via `fpga/pynq_z2/constrs/pynq_z2_stage2.xdc` mapping PMOD JA pins.
  - Automated Vivado synthesis and bitstream generation.
* **What you will learn:**
  - Writing metastability-hardened CDC synchronizers, edge detection logic in Verilog, and integrating frozen ASIC macros into FPGA fabric.
* **Verification Criteria:**
  - Clean Vivado timing report: Zero Worst Negative Slack ($\text{WNS} > 0.0\text{ ns}$) at $50\text{ MHz}$ core clock.
  - Bitstream `scim_pynq_stage2.bit` generated and verified on hardware.

---

### Milestone 3: STM32 Hardware SPI Coprocessor Driver & Diagnostic Loopback
* **What is being built:**
  - Refactoring `firmware/stm32_kws/scim_coprocessor.c` and `.h`:
    - Replaces internal C simulation with hardware `SPI3` peripheral and GPIOs (`PB13`, `PB5`, `PB4`, `PG9`, `PF5`, `PC9`, `PH13`).
    - Configures DMA or interrupt-driven SPI transfers at $10\text{--}20\text{ MHz}$.
  - Diagnostic test program (`firmware/stm32_kws/test_spi_scim_loopback.c`):
    - Sends deterministic test matrices (e.g. identity matrix, all +1s) to the FPGA.
    - Reads back 16 accumulator channels and compares against Python golden reference `model/sim_scim.py`.
* **What you will learn:**
  - Configuring ARM Cortex-M33 SPI peripherals, low-overhead embedded drivers, and automated board-to-board hardware regression testing.
* **Verification Criteria:**
  - **Bit-exact 0 LSB discrepancy** between FPGA hardware readback and Python reference across 100 test vectors.

---

### Milestone 4: End-to-End Live Voice Co-Emulation Demo & Waveform Snooping
* **What is being built:**
  - Flashing full keyword spotting firmware to STM32, routing all acoustic neural network layers (Layer 1, Layer 3, Layer 5) to the PYNQ-Z2 FPGA hardware in real time.
  - Live serial monitor HUD reporting round-trip SPI bus latency, computation time, and real-time class predictions.
  - Logic analyzer hookup guide using PMOD B (`JB`) snooping pins on PYNQ-Z2 to inspect live Wallace tree accumulation in GTKWave / DSLogic.
* **What you will learn:**
  - Real-time hardware-in-the-loop (HIL) profiling, measuring the true dynamic energy and latency advantage of hardware SCIM acceleration vs. CPU software emulation.
* **Verification Criteria:**
  - Real-time voice spotting of **"YES"**, **"NO"**, **"STOP"**, **"GO"** executing on physical FPGA gates with Green (`LD7`) and Red (`LD6`) LED activation.
  - Total inference latency under $35\text{ ms}$ per 650 ms window.

---

## 4. Interactive Learning Checkpoints & Questions for the User

Before we start Milestone 1, please review these 3 design trade-offs:

1. **Jumper Wiring Preference:**
   - Do you have a standard **6-pin or 12-pin female-to-female PMOD ribbon cable**, or will you be using **individual DuPont female-to-female jumper wires** between the STM32 CN4 header and PYNQ-Z2 JA header? (Both work perfectly; ribbon cables offer slightly lower loop inductance).
2. **Initial SPI Clock Speed:**
   - We recommend starting at **$10\text{ MHz}$ SPI clock** during Milestone 1 & 2 for maximum noise margin and forgiving signal integrity on bench jumpers, then ramping up to **$20\text{ MHz}$** once verified. Does that sound good?
3. **PYNQ-Z2 Programming Mode:**
   - Would you prefer programming the FPGA bitstream directly over JTAG/OpenOCD/Vivado, or loading it via the PYNQ Python environment (`Overlay("scim_stage2.bit")`)?

---

> [!IMPORTANT]
> **Learning-First Mandate Gate:**
> No code, Verilog RTL, or driver files have been modified yet.
> Please review the architectural plan and questions above, and reply with **"Approved"** (plus any notes or answers to the questions) when you are ready to begin **Milestone 1**!
