# Stage 2 Hardware & RTL Waveform Snooping Guide (PYNQ-Z2 PMOD B)

This guide explains how to visually inspect every microarchitectural event of the **CIMTinyTO** core during Stage 2 Multi-Board Co-Emulation:
1. **RTL Simulation Waveforms** via `Icarus Verilog` + **GTKWave** (`/usr/bin/gtkwave`, already installed).
2. **Live Physical FPGA Silicon Waveforms** via **PYNQ-Z2 PMOD B (`JB`)** + **DSLogic Plus** (**DSView**).

---

## 1. Instant Simulation Waveforms in GTKWave (Zero Hardware Setup Required)

To generate a full cycle-accurate VCD dump of `spi_to_tt_bridge.v` driving the frozen `tt_um_scim_core.v` RTL under an asynchronous SPI master:

```bash
iverilog -g2005 -Wall -o /tmp/tb_spi_bridge.vvp \
  test/tb_spi_to_tt_bridge.v fpga/pynq_z2/rtl/spi_to_tt_bridge.v \
  src/tt_um_scim_core.v src/lfsr8_galois.v src/scim_sng_bank.v src/scim_pe.v \
  src/scim_compressor_42.v src/scim_wallace_tree.v src/scim_accumulator.v src/scim_weight_mem.v

vvp /tmp/tb_spi_bridge.vvp +dump_vcd
gtkwave /tmp/stage2_spi_bridge.vcd &
```

Recommended signals to add in GTKWave:
* **External Async PMOD A Bus:** `spi_cs_n_i`, `spi_sck_i`, `spi_mosi_i`, `spi_miso_o`, `core_busy_o`
* **50 MHz CDC Synchronizers:** `dut.sck_sync`, `dut.sck_rise`, `dut.cs_sync`, `dut.cs_active`
* **Frozen ASIC Core (`u_scim_core`):** `core_w_shift_en`, `core_wr_act`, `core_ctrl_strobe`, `u_scim_core.state`, `u_scim_core.cycle_cnt[7:0]`

---

## 2. Live Physical Silicon Capture: PYNQ-Z2 PMOD B (`JB`) + DSLogic Plus

Every **PMOD B (`JB`, lower 2×6 socket on PYNQ-Z2)** output pin mirrors an internal 50 MHz control signal through a protective $200\,\Omega$ series resistor, so clipping your logic analyzer causes zero signal loading on the live STM32 $\leftrightarrow$ FPGA SPI bus on PMOD A.

### 2.1 Probe-to-Socket Wiring Map (`PMOD B / JB`)
*(Connect your logic analyzer **GND** fly-lead to **PMOD B Pin 5 (`GND`)** first; leave **Pins 6 & 12 (`3V3`)** disconnected.)*

| DSLogic Ch | PMOD B Pin | Zynq-7020 Ball | Internal Signal | Expected Hardware Signature |
| :---: | :--- | :---: | :--- | :--- |
| **CH0** | **Pin 1** (Top-Right) | `W14` | `sck_sync[1]` | Synchronized STM32 5 MHz SPI clock inside 50 MHz domain |
| **CH1** | **Pin 2** | `Y14` | `cs_active` | **HIGH** throughout each STM32 SPI packet *(good SPI trigger)* |
| **CH2** | **Pin 3** | `T11` | `bridge_busy` | **HIGH for ~7.1 µs** during compute + auto-readout *(best compute trigger!)* |
| **CH3** | **Pin 4** | `T10` | `core_done` | Asserts **HIGH** after 256 Galois LFSR + Wallace cycles |
| **CH4** | **Pin 7** (Bottom-Right) | `V16` | `core_w_shift_en` | **256** single-cycle (20 ns) pulses during stationary weight load (`CMD 0x01`) |
| **CH5** | **Pin 8** | `W16` | `core_wr_act` | **16** single-cycle (20 ns) pulses loading Mel bins `0..15` (`CMD 0x02`/`0x05`) |
| **CH6** | **Pin 9** | `V12` | `core_ctrl_strobe` | `1` setup strobe + `1` compute start strobe + `32` auto-readout address strobes |
| **CH7** | **Pin 10** | `W13` | `core_overflow` | 13-bit accumulator saturation flag (normally stays **LOW**) |

*(Optional: For SPI protocol decoding in DSView, clip 4 channels directly across STM32 `CN4` / PMOD A Pins 1–4 (`CS_N`, `MOSI`, `MISO`, `SCK`) and enable DSView's built-in **SPI Decoder** at CPOL=0, CPHA=0!)*

### 2.2 Installing & Configuring DSView on Ubuntu 24.04
DreamSourceLab's **DSView** GUI is not bundled in Ubuntu 24.04's default `apt` repository. To use your **DSLogic Plus**:
1. Download the official Linux release (`DSView` AppImage or `.tar.gz` + udev rules) from DreamSourceLab (`https://www.dreamsourcelab.com/download/`).
2. Configure DSLogic Plus capture settings before pressing **Start**:
   * **Voltage Threshold:** `1.6 V` (matches $+3.3\text{V}$ LVCMOS midpoint).
   * **Sample Rate:** **`200 MHz`** (or `100 MHz`) — required to cleanly capture `20 ns` single-cycle 50 MHz FPGA strobes (`w_shift_en`, `wr_act`, `ctrl_strobe`).
   * **Trigger:** Rising Edge on **CH2 (`bridge_busy`)** to capture a single `~7.1 µs` SCIM compute + readout burst, OR Rising Edge on **CH1 (`cs_active`)** to capture the full 32-frame weight-stationary voice inference sequence!
   * **VCD Export:** In DSView, use *File $\to$ Export $\to$ VCD* to inspect real physical captures side-by-side inside `gtkwave`.
