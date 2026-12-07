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
│  │ DMA Ring Buffer (16 kHz)  │  7x Male-to-Male      │  ┌────────────────────────────────────────┐  │  │
│  │ CMSIS-DSP 16-Mel Engine   │  DuPont Jumpers       │  │ 2-FF CDC Synchronizers & SPI Bridge    │  │  │
│  │                           │  (3.3V LVCMOS SPI1)   │  └──────────────────┬─────────────────────┘  │  │
│  │ STM32 SPI Master (SPI1)   │──────────────────────▶│                     ▼                        │  │
│  │ PE15 (MOSI) / PE13 (SCK)  │                       │  ┌────────────────────────────────────────┐  │  │
│  │ PA4 (CS_N)  / PG7 (RST_N) │                       │  │ tt_um_scim_core.v (Frozen Verilog RTL) │  │  │
│  │                           │◀──────────────────────│  │ • 16x16 Bipolar Stationary Weights     │  │  │
│  │ Telemetry HUD & LED Logic │  PE14 (MISO) / PE4    │  │ • 16-Ch Galois LFSR SNG Banks          │  │  │
│  │ (Green LD7 / Red LD6)     │   (BUSY / DONE)       │  │ • XNOR PE Array & Wallace Trees        │  │  │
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

### 1.3 Electrical Voltage Compatibility & Logic Levels (Schematic-Verified ✅)
* **STM32 B-U585I-IOT02A (`UM2839` Fig. 14, p. 18):** Fixed **$+3.3\text{V}$** LDO (`U19`: `ST1L05APU33R`) supplies `VDD_MCU` via `JP3` and `CN4` (`3V3`). No 1.8V selector exists. Thresholds: $V_{OH} \ge 2.90\text{V}$, $V_{OL} \le 0.40\text{V}$, $V_{IH} \ge 2.31\text{V}$, $V_{IL} \le 0.99\text{V}$.
* **PYNQ-Z2 FPGA (`TUL_PYNQ_Schematic_R12.pdf` Sheets 3, 11, 12, 14):** TI `TPS65400RGZ` `SW2` supplies fixed `VCC3V3 = +3.3V` to Bank 34 (`VCCO_34`), powering all `PMOD A` and `PMOD B` pins through $200\,\Omega$ 1% series resistors (`R1–R8`). Thresholds: $V_{OH} \ge 2.90\text{V}$, $V_{OL} \le 0.40\text{V}$, $V_{IH} \ge 2.00\text{V}$, $V_{IL} \le 0.80\text{V}$.

| Signal Direction | High Noise Margin ($V_{OH} - V_{IH}$) | Low Noise Margin ($V_{IL} - V_{OL}$) | Overvoltage Risk? |
| :--- | :---: | :---: | :---: |
| **STM32 $\to$ PYNQ-Z2** (`CS_N`, `MOSI`, `SCK`, `RST_N`) | $2.90 - 2.00 = \mathbf{+0.90\text{V}}$ | $0.80 - 0.40 = \mathbf{+0.40\text{V}}$ | **None** ($3.3\text{V} < 3.45\text{V}$ abs max) |
| **PYNQ-Z2 $\to$ STM32** (`MISO`, `BUSY`) | $2.90 - 2.31 = \mathbf{+0.59\text{V}}$ | $0.99 - 0.40 = \mathbf{+0.59\text{V}}$ | **None** ($3.3\text{V} = V_{DD}$) |

* **Silicon Safety Verdict:** Both boards operate at **100% compatible $+3.3\text{V}$ LVCMOS** with generous bidirectional noise margins. No level shifters or voltage dividers are needed, provided **Pins 6 & 12 (`3V3`) remain UNCONNECTED**.

### 1.4 Architectural Trade-Off Analysis

| Interconnect Architecture | Wire Count | Max Throughput | Hardware Complexity | Failure Mode & Silicon Reality |
| :--- | :---: | :---: | :---: | :--- |
| **Option A: Full Parallel Tiny Tapeout Bus (Direct GPIO)** | 24 pins (2 full PMODs) | 50 MB/s (1 cycle/byte) | Low (direct pin mapping) | **High Risk:** 24 jumper wires create massive skew between bits; ground bounce from 8 simultaneous switching pins; high GPIO pin consumption. |
| **Option B: Synchronous SPI Slave Bridge IP (Recommended)** | **6 pins** (1 PMOD row) | 2.5 MB/s (@ 20 MHz SPI) | Medium (verilog SPI deserializer) | **Optimal:** Exact emulation of final Stage 3 ASIC carrier board; minimal wiring (6 wires); clean CDC; low EMI. |
| **Option C: UART Telemetry Bridge** | 3 pins (TX, RX, GND) | 0.1 MB/s (@ 1 Mbps) | Low | **Too Slow:** 16-channel spectrogram frames transfer too slowly, introducing 50+ ms inference lag. |

**Selected Approach:** **Option B (Synchronous SPI Slave Bridge IP)**. It mirrors the exact interface of the Tiny Tapeout carrier board we will use in Stage 3 (Pillar 7), while using only 6 reliable jumper wires.

---

## 2. Microarchitecture & Pinout Protocol Specification

### 2.1 Physical Wiring & Pin Mapping Table (Schematic-Verified ✅)

> **Verified Against Official Project Manuals & Schematics:**
> * STM32 B-U585I-IOT02A User Manual (`FeasibilityStudy/um2839-discovery-kit-for-iot-node-with-stm32u5-series-stmicroelectronics.pdf`, Rev 4, Section 7.13, Table 27, p. 35 & Fig. 3, p. 9)
> * PYNQ-Z2 User Manual (`FeasibilityStudy/pynqz2_user_manual_v1_0.pdf`, Section 16, Fig. 16.1 & Table 13, pp. 23–24)
> * PYNQ-Z2 Official Schematic (`FeasibilityStudy/TUL_PYNQ_Schematic_R12.pdf`, Sheet 3 & Sheet 11)

The connection interfaces the STM32 **Pmod™ Female Socket (`CN4`)** to the PYNQ-Z2 **Pmod A Female Socket (`PMODA` / `JA`)** using **7 individual male-to-male DuPont jumper wires**:

```
        STM32 B-U585I (CN4 Female Socket)        PYNQ-Z2 FPGA (PMOD A / JA Female Socket)
      ┌───────────────────────────────────┐   ┌──────────────────────────────────────────┐
Pin 1 │ PA4  (STMOD+.1_SPI1_NSS  / CS_N)  │──▶│ Pin 1 (JA1_P, Y18, 200Ω) - spi_cs_n      │
Pin 2 │ PE15 (STMOD+.1_SPI1_MOSI / MOSI)  │──▶│ Pin 2 (JA1_N, Y19, 200Ω) - spi_mosi      │
Pin 3 │ PE14 (STMOD+.1_SPI1_MISO / MISO)  │◀──│ Pin 3 (JA2_P, Y16, 200Ω) - spi_miso      │
Pin 4 │ PE13 (STMOD+.1_SPI1_SCK  / SCK)*  │──▶│ Pin 4 (JA2_N, Y17, 200Ω) - spi_sck       │
Pin 5 │ GND  (Common Digital Ground)      │═══│ Pin 5 (GND)              - Common Ground │
Pin 6 │ 3V3  (DO NOT CONNECT!)            │ X │ Pin 6 (VCC3V3)           - UNCONNECTED!  │
Pin 7 │ PE4  (STMOD+.1_INT / BUSY_DONE)   │◀──│ Pin 7 (JA3_P, U18, 200Ω) - core_busy     │
Pin 8 │ PG7  (STMOD+.1_RST / RST_N)**     │──▶│ Pin 8 (JA3_N, U19, 200Ω) - core_rst_n    │
Pin 9 │ NC                                │   │ Pin 9 (JA4_P, W18, 200Ω) - Spare         │
Pin10 │ NC                                │   │ Pin10 (JA4_N, W19, 200Ω) - Spare         │
Pin11 │ GND  (Optional 2nd Ground)        │   │ Pin11 (GND)              - Optional GND  │
Pin12 │ 3V3  (DO NOT CONNECT!)            │ X │ Pin12 (VCC3V3)           - UNCONNECTED!  │
      └───────────────────────────────────┘   └──────────────────────────────────────────┘
```

#### View A — Looking Straight INTO Either Female Pmod Socket (Board Lying Flat, Components UP):
```
  TOP ROW (upper holes, away from PCB):
  ┌──────────────┬──────────────┬──────────────┬──────────────┬──────────────┬──────────────┐
  │ Pin 6: 3V3   │ Pin 5: GND   │ Pin 4: SCK   │ Pin 3: MISO  │ Pin 2: MOSI  │ Pin 1: CS_N  │
  │  (X EMPTY!)  │  [Wire 5]    │  [Wire 4]    │  [Wire 3]    │  [Wire 2]    │  [Wire 1]    │
  ├──────────────┼──────────────┼──────────────┼──────────────┼──────────────┼──────────────┤
  │ Pin 12: 3V3  │ Pin 11: GND  │ Pin 10: NC   │ Pin 9: NC    │ Pin 8: RST_N │ Pin 7: BUSY  │
  │  (X EMPTY!)  │  (optional)  │  (empty)     │  (empty)     │  [Wire 7]    │  [Wire 6]    │
  └──────────────┴──────────────┴──────────────┴──────────────┴──────────────┴──────────────┘
  BOTTOM ROW (lower holes, right against the PCB surface)
        ▲                                                                          ▲
  • STM32 CN4:  Closest to LD3 LED & CN8 USB-C      • STM32 CN4:  Closest to STM32 butterfly logo ("1" & "7")
  • PYNQ PMODA: Closest to PMOD B lower socket      • PYNQ PMODA: Closest to HDMI port & JP1 boot jumper
```

#### View B — Top-Down Bench Layout (Both Boards Flat, Face-Up, Side-by-Side):
```
       STM32 B-U585I (Face-Up)                          PYNQ-Z2 (Face-Up, Upper Socket = PMOD A)
   ┌───────────────────────────┐                     ┌──────────────────────────────────────────┐
   │  [CN3 STMod+]  (STM32)    │                     │   [RPi 40-pin Header]         [HDMI]     │
   │  PCB silkscreen "1" ──▶ ┌─┴─┐                   │                               [JP1]      │
   │    TOP ROW   BOT ROW    │1│7│══ Wire 1 (CS_N) ══════════════════════════════════════════▶│1│7│
   │    PA4       PE4        │ │ │══ Wire 6 (BUSY) ◀══════════════════════════════════════════│ │ │
   │    PE15      PG7        │2│8│══ Wire 2 (MOSI) ══════════════════════════════════════════▶│2│8│
   │                         │ │ │══ Wire 7 (RST_N) ═════════════════════════════════════════▶│ │ │
   │    PE14      (empty)    │3│9│══ Wire 3 (MISO) ◀══════════════════════════════════════════│3│9│
   │    PE13      (empty)    │4│10══ Wire 4 (SCK)  ══════════════════════════════════════════▶│4│10
   │    GND       (opt GND)  │5│11══ Wire 5 (GND)  ═══════════════════════════════════════════│5│11
   │    3V3 (X)   3V3 (X)    │6│12   ✖ DO NOT CONNECT PIN 6 OR PIN 12! ✖                     │6│12
   │               [CN8 USB-C]└─┬─┘                  │                             [PMOD B]     │
   └───────────────────────────┘                     └──────────────────────────────────────────┘
```

#### 7-Wire Safe Hookup Checklist (Connect ONLY After Gate-4 Standalone Loopback Passes & Both Boards Are Powered OFF):
| Wire # | Suggested Color | STM32 `CN4` Hole | PYNQ-Z2 `PMOD A` Hole | Signal | Direction |
| :---: | :--- | :--- | :--- | :--- | :--- |
| **Wire 5 (FIRST!)** | **Black** | **Pin 5** (Top row, 2nd from `CN8` end) | **Pin 5** (Top row, 2nd from `PMOD B` end) | `GND` | Common Reference |
| **Wire 1** | Yellow | **Pin 1** (Top row, corner by `STM32` logo) | **Pin 1** (Top row, corner by `HDMI`) | `CS_N` (`PA4` $\to$ `Y18`) | STM32 $\to$ FPGA |
| **Wire 2** | Blue | **Pin 2** (Top row, 2nd from top) | **Pin 2** (Top row, 2nd from top) | `MOSI` (`PE15` $\to$ `Y19`) | STM32 $\to$ FPGA |
| **Wire 3** | Green | **Pin 3** (Top row, 3rd from top) | **Pin 3** (Top row, 3rd from top) | `MISO` (`PE14` $\leftarrow$ `Y16`) | FPGA $\to$ STM32 |
| **Wire 4** | Orange | **Pin 4** (Top row, 4th from top) | **Pin 4** (Top row, 4th from top) | `SCK` (`PE13` $\to$ `Y17`) | STM32 $\to$ FPGA |
| **Wire 6** | White | **Pin 7** (Bottom row, under Pin 1) | **Pin 7** (Bottom row, under Pin 1) | `BUSY` (`PE4` $\leftarrow$ `U18`) | FPGA $\to$ STM32 |
| **Wire 7** | Purple | **Pin 8** (Bottom row, under Pin 2) | **Pin 8** (Bottom row, under Pin 2) | `RST_N` (`PG7` $\to$ `U19`) | STM32 $\to$ FPGA |
| **—** | *(NONE)* | **Pins 6 & 12 (`3V3`)** | **Pins 6 & 12 (`3V3`)** | **LEAVE EMPTY!** | Power Isolation |

> [!CAUTION]
> **CRITICAL PHYSICAL SAFETY GUARDRAILS (READ BEFORE PLUGGING IN WIRES!):**
> 1. **NEVER Use a Straight 12-Pin Pmod Ribbon Cable Between Two Host Boards!**
>    - Both `CN4` (STM32) and `PMOD A` (PYNQ-Z2) are **female** right-angle sockets facing outward. Bridging them face-to-face with a straight ribbon cable **mirrors left-to-right** (mapping Pin 1 $\leftrightarrow$ Pin 6 `3V3` and Pin 2 $\leftrightarrow$ Pin 5 `GND`, creating a **direct power short!**) and ties both 3.3V regulators together!
>    - **Mandatory Safe Method:** Use **7 individual Male-to-Male DuPont jumper wires** connecting Pin $k \leftrightarrow$ Pin $k$ for Pins `1, 2, 3, 4, 5, 7, 8` only.
> 2. **Power Isolation Rule (Pins 6 & 12):**
>    - Both boards are independently powered via USB. **Pins 6 and 12 (`3V3`) MUST remain UNCONNECTED** (no $200\,\Omega$ protection exists on power pins—they can source up to $1\text{ A}$). **Only Pin 5 (`GND`)** (and optionally Pin 11 `GND`) must be connected.
> 3. **Built-In FPGA I/O Protection:**
>    - Per `TUL_PYNQ_Schematic_R12.pdf` Sheet 3, all 8 PMOD A signal pins (`JA1_P` through `JA4_N`) include built-in **$200\,\Omega$ 1% series current-limiting resistors (`R1–R8`)** and ESD diode arrays, capping accidental I/O contention current to $3.3\text{V} / 200\,\Omega = 16.5\text{ mA}$.
> 4. **Shared Connectors Notice:**
>    - On STM32 B-U585I: `CN4` (Pmod) shares signals with `CN3` (STMod+1) and Arduino `CN13` (`D11–D13`); keep `CN3` and Arduino `D11–D13` empty.
>    - On PYNQ-Z2: `PMOD A` shares signals with the Raspberry Pi 40-pin header; keep the Raspberry Pi header empty.

### 2.2 Board Pinout Cross-Reference (100% Schematic-Verified ✅)

| Function | STM32 Pin | STM32 Peripheral / AF | PYNQ-Z2 Pin | Zynq-7020 Ball (Bank 34) | Direction (STM32 Ref) | Electrical Spec |
| :--- | :--- | :--- | :--- | :--- | :---: | :---: |
| **SPI Chip Select** | `PA4` | GPIO Output (Software CS) / `STMOD+.1_SPI1_NSS` | PMOD A Pin 1 | `Y18` (`JA1_P`, $200\,\Omega$) | Output $\to$ Input | 3.3V LVCMOS |
| **SPI Data Out (MOSI)** | `PE15` | `GPIO_AF5_SPI1` (`SPI1_MOSI`) | PMOD A Pin 2 | `Y19` (`JA1_N`, $200\,\Omega$) | Output $\to$ Input | 3.3V LVCMOS |
| **SPI Data In (MISO)** | `PE14` | `GPIO_AF5_SPI1` (`SPI1_MISO`) | PMOD A Pin 3 | `Y16` (`JA2_P`, $200\,\Omega$) | Input $\leftarrow$ Output | 3.3V LVCMOS |
| **SPI Serial Clock** | `PE13`* | `GPIO_AF5_SPI1` (`SPI1_SCK`) | PMOD A Pin 4 | `Y17` (`JA2_N`, $200\,\Omega$) | Output $\to$ Input | 3.3V LVCMOS |
| **Common Ground** | `GND` | Ground Plane | PMOD A Pin 5 | `GND` | Reference | $0.0\text{V}$ |
| **Hardware Ready/Busy** | `PE4` | GPIO Input (`STMOD+.1_INT`) | PMOD A Pin 7 | `U18` (`JA3_P`, $200\,\Omega$) | Input $\leftarrow$ Output | 3.3V LVCMOS |
| **Hardware Reset** | `PG7`** | GPIO Output (`STMOD+.1_RST`) | PMOD A Pin 8 | `U19` (`JA3_N`, $200\,\Omega$) | Output $\to$ Input | 3.3V LVCMOS |

**Critical STM32U585 Hardware Initialization Requirements:**
1. **Board Switch Multiplexer (`PH13`):** Per UM2839 Table 27, `PH13` (`STMOD+.UART2_SPI1_SEL`) **must be configured as GPIO Output LOW (`0`)** at power-up to route `SPI1` (`PA4`, `PE15`, `PE14`, `PE13`) to `CN4` instead of `UART2`.
2. **`*` Blue Arduino LED (`LD2`) Note:** `PE13` (`SPI1_SCK`) is also tied to the blue `LD2` LED via a buffer/transistor (`Q3`, UM2839 p. 31 & 39)—this creates zero conflict and provides a handy visual activity indicator when SPI1 clocks!
3. **`**` STM32U5 `VDDIO2` Power Domain (`PG7`):** On STM32U585, `GPIOG[15:2]` reside on the independent `VDDIO2` supply rail, which is electrically isolated at reset. Firmware **must** call `HAL_PWREx_EnableVddIO2()` before toggling `PG7` (`RST_N`), otherwise `PG7` remains high-Z!
4. **PMOD B (`JB`) Logic Analyzer Snooping Pins (Schematic-Verified via `TUL_PYNQ_Schematic_R12.pdf` Sheet 11):**
   - `JB1_P` (Pin 1) = `W14`, `JB1_N` (Pin 2) = `Y14`, `JB2_P` (Pin 3) = `T11`, `JB2_N` (Pin 4) = `T10`
   - `JB3_P` (Pin 7) = `V16`, `JB3_N` (Pin 8) = `W16`, `JB4_P` (Pin 9) = `V12`, `JB4_N` (Pin 10) = `W13`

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

### Milestone 1: Physical Interconnect, Pin-to-Pin Wiring Guide & Standalone STM32 CN4 Self-Test
* **What is being built:**
  - `firmware/stm32_kws/scim_hw_spi1.h` & `.c`: Hardware `SPI1` master driver (`10 MHz`, Mode 0, `GPIO_AF5_SPI1`, `PH13 = LOW` board mux, `HAL_PWREx_EnableVddIO2()` for `PG7`).
  - UART diagnostic commands in `firmware/stm32_kws/main.c` (`'T'` = 297-byte `SPI1` loopback self-test, `'G'` = slow `0V <-> 3.3V` toggle on `PA4` & `PG7`).
  - `scripts/test_stm32_cn4_loopback.py`: Host Python verification runner.
* **Standalone Gate-4 Verification Procedure (Before Touching PYNQ-Z2):**
  1. Connect STM32 B-U585I via USB-C (`CN8`), keeping PYNQ-Z2 disconnected, and flash firmware:
     ```bash
     cd firmware/stm32_kws && make flash
     ```
  2. Insert **ONE** male-to-male DuPont jumper between `CN4 Pin 2 (PE15 MOSI)` and `CN4 Pin 3 (PE14 MISO)`.
  3. Run the automated self-test (expect `[SELFTEST_PASS] 297/297 bytes bit-exact @ 10 MHz SPI1`):
     ```bash
     .venv/bin/python3 scripts/test_stm32_cn4_loopback.py
     ```
  4. Optional multimeter check on `Pin 1 (PA4 CS_N)` and `Pin 8 (PG7 RST_N)` (proves `VDDIO2` works):
     ```bash
     .venv/bin/python3 scripts/test_stm32_cn4_loopback.py --gpio
     ```
  5. Remove the loopback jumper, power OFF both boards, and wire the 7 safe jumpers per View A / View B above.
* **What you will learn:**
  - Independent MCU power domains (`VDDIO2` for `GPIOG`), analog mux PCB routing (`PH13`), transmission-line slew control, CMOS crowbar protection, and why isolating the MCU bus before connecting an FPGA prevents hardware faults.
* **Verification Criteria:**
  - `make all` builds cleanly with 0 errors; **30/30 pytest** passes.
  - 297/297 byte bit-exact loopback on physical STM32 `CN4` @ 10 MHz; clean `0.0V <-> 3.3V` toggle on `PA4` & `PG7`.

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
    - Replaces internal C simulation with hardware `SPI1` peripheral (`GPIO_AF5_SPI1`) and verified GPIOs (`PA4`, `PE15`, `PE14`, `PE13`, `PE4`, `PG7`, plus multiplexer select `PH13 = LOW` and `HAL_PWREx_EnableVddIO2()` for `PG7`).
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

1. **Jumper Wiring Availability:**
   - Since both STM32 `CN4` and PYNQ-Z2 `PMOD A` are **2×6 female sockets**, do you have **7 individual male-to-male DuPont jumper wires** (shortest length available, ideally 10–15 cm) ready on your bench?
2. **Initial SPI Clock Speed:**
   - We recommend starting at **$10\text{ MHz}$ SPI clock** during Milestone 1 & 2 for maximum noise margin and forgiving signal integrity on bench jumpers, then ramping up to **$20\text{ MHz}$** once verified. Does that sound good?
3. **PYNQ-Z2 Programming Mode:**
   - Would you prefer programming the FPGA bitstream directly over JTAG/OpenOCD/Vivado, or loading it via the PYNQ Python environment (`Overlay("scim_stage2.bit")`)?

---

> [!IMPORTANT]
> **Learning-First Mandate Gate:**
> No code, Verilog RTL, or driver files have been modified yet.
> Please review the architectural plan and questions above, and reply with **"Approved"** (plus any notes or answers to the questions) when you are ready to begin **Milestone 1**!
