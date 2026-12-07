# CIMTinyTO Architecture Deep-Dive: Accuracy Diagnosis, Latency Scaling, TSMC DCIM Comparison, and Late-2027 Publication Roadmap

**Date:** 2026-12-07  
**Machine Session:** Laptop (`juliusli-MSI`) — Architectural Review & Publication Planning  
**Applies To:** Frozen `tt_um_scim_core.v` (`ttsky26d`), Pillar 6.1 (`MicroResNet16`), Pillar 6.2 (`KWS_SCIM_16`), Pillar 6.3–6.4, and Pillar 7 (June 2027 Silicon)

---

## Executive Summary

A core engineering question in Edge-AI accelerator design is separating **silicon hardware physics** from **neural network architecture**. Although our initial Pillar 6.1 (Vision) and Pillar 6.2 (Voice KWS) models showed weak real-world accuracy (`26.0%` CIFAR-10 10-class, `32.3%` Fashion-MNIST, `51.0%` CIFAR-10 4-class, and weak live `"GO"`/`"NO"` KWS margins), **the limitation is NOT caused by stochastic CIM noise, compute latency, or live streaming vs. still images**.

* **Hardware & Math Integrity Verified:** In Mode 1 (Hybrid ReLU), hardware matches ideal integer dot products within `< 0.2%` on the 8-bit Galois LFSR sweep (`N = 255/256`), and live STM32 + PYNQ-Z2 FPGA co-emulation matched `SCIMRTLGoldenModel` at **0 LSB across 6,240/6,240 accumulators**.
* **True Root Cause:** Model architecture and parameter starvation — restricting models to `1×1` pointwise convolutions only, fixed non-learnable blurs, Global Average Pooling (GAP), and extreme memory budgets (`192 B` / `96 B`) without tiling larger spatial/temporal `3×3` filters onto the `16×16` macro.
* **Path Forward:** Without modifying a single gate of `src/tt_um_scim_core.v`, matrix tiling and temporal pyramid pooling can lift application accuracy into publishable territory (`> 90%` KWS/Vibration) within real-time latency budgets. Looking ahead to a potential **V2** chip and **late-2027 publications**, comparing our stochastic standard-cell architecture against TSMC's deterministic Digital SRAM-CIM (DCIM) macros highlights clear, defensible silicon novelties.

---

## 1. Root-Cause Diagnosis of Pillar 6.1 & Pillar 6.2 Accuracy

### 1.1 Ruling Out Non-Culprits

| Suspected Cause | Verdict | Evidence Observed in Repository |
| :--- | :--- | :--- |
| **Stochastic CIM noise / hardware error** | **Not the culprit (`< 0.2%`)** | Static `{-1, +1}` DFF weights + deterministic full-period 8-bit LFSR sweep (`N = 255/256`) yields `< 0.12%` stochastic error; PYNQ-Z2 FPGA achieved **0 LSB error across 6,240/6,240 accumulators** against `SCIMRTLGoldenModel`. |
| **Compute speed / live camera vs. still images** | **Not the culprit** | Even offline on static test sets in PyTorch (`micro_resnet_weights_*.json`), accuracy already caps at `26.01%` (CIFAR-10 10-class), `32.27%` (Fashion-MNIST), and `51.0%` (CIFAR-10 4-class). Tier 3 DMA runs at ~25–44 FPS and Stage 2 KWS FPGA compute takes ~6.5 ms (`35 ms` end-to-end vs. `96 ms` hop). |
| **Physical `16×16` array size ("too small")** | **Not intrinsically** | Like a `16×16` GPU Tensor Core, a `16×16` CIM array is a **compute tile**. Arbitrary larger convolutions and channel widths execute cleanly by tiling into `16×16` blocks and accumulating partial sums on the FPGA/host. |

### 1.2 The Four Ranked Root Causes

1. **Missing Learnable Spatial & Temporal Filters (`1×1` Convs + Global Average Pooling):**
   * **Pillar 6.1 (`fpga/pynq_z2/micro_resnet/micro_resnet_qat.py`):** Every learned layer (`stem`, `res1_conv1/2`, `res2_conv1/2`) is a `1×1` pointwise convolution acting on one pixel at a time. The only spatial filter is a fixed, non-learnable `3×3` box blur (`DepthwiseSmooth3x3`, all weights `1/9`), followed by **Global Average Pooling (GAP)**. The network behaves largely like a spatial-agnostic color histogram—explaining why grayscale **Fashion-MNIST collapsed to 32.27%**.
   * **Pillar 6.2 (`kws/kws_model.py`):** Uses `1×1` frequency-mixing convolutions + a fixed 3-tap `[0.25, 0.50, 0.25]` blur + **Global Temporal Average Pooling**. Time-averaging collapses an utterance into an unordered bag of frequencies. `"YES"` (`/j-ɛ-s/`) and `"STOP"` (`/s-t-ɑ-p/`) retain a distinct `3–4 kHz` `/s/` sibilant energy signature, whereas `"GO"` (`/g-oʊ/`) and `"NO"` (`/n-oʊ/`) share the same `/oʊ/` vowel for ~85% of the word—diluting their distinguishing `30–50 ms` consonant onset by ~10×.
2. **Extreme Parameter Starvation (`192 B` / `96 B`):**
   * `MicroResNet16` uses `6 × 256 bits = 192 bytes`; `KWS_SCIM_16` uses `3 × 256 bits = 96 bytes`.
   * Practical BNNs in literature require **100×–1,000× more parameters** (still small in absolute memory): ~3–24 KB for `>90%` Speech Commands KWS (`DS-CNN-S`) and ~50–200 KB of 1-bit weights for `~85–88%` CIFAR-10.
3. **1-Bit Quantization Amplifying Narrow `16`-Channel Bottlenecks & Classifier Heads:**
   * On wide CNNs, 1-bit weights (`{-1, +1}`) with 8-bit activations typically cost `~3–8%` accuracy vs. FP32. At only `16` channels, each neuron has only `16` sign bits to carve decision boundaries, and binarizing the final classifier head (`16 → 6` or `16 → 10`) severely limits fine margin separation between acoustically close classes (`"GO"` vs. `"NO"`).
   * Standard BNN practice (XNOR-Net, ReActNet) keeps the tiny first/last layers in higher precision (INT8) on the host MCU/CPU while offloading heavy convolutional MACs to the 1-bit CIM array.
4. **Live Webcam Domain Shift (Vision Only):**
   * CIFAR-10 consists of centered `32×32` thumbnails of 10 rigid classes (`frog`, `deer`, `ship`, etc.). Downsampling a cluttered 1080p desk/room webcam frame to `32×32` forces softmax to classify out-of-distribution scenes.

### 1.3 Making the Frozen `16×16` Silicon Accurate (Zero RTL Changes)
* **Tile Larger `3×3` / `k=3` Convolutions (`im2col`):** A learnable `3×3` conv with `16 → 32` channels is a `(9×16) × 32 = 144 × 32` GEMM executed as `18` calls to the exact frozen `16×16` SCIM tile, with partial sums accumulated on the host/FPGA.
* **Restore Temporal Order in KWS:** Use **3-Segment Begin/Middle/End Temporal Pyramid Pooling** or tiled 1D `k=3` temporal convolutions (`48 × 16 = 3 tiles`) to preserve consonant onset (`/g/` vs. `/n/`).
* **Keep Classifier Head in INT8 on Host:** A `48 → 6` INT8 head is only `288` MACs (`< 2 µs` on STM32 Cortex-M33), leaving `> 95%` of compute on the SCIM macro.
* **Domain-Matched Datasets:** Full Speech Commands v2 + personal calibration for KWS; MNIST/Fashion-MNIST or custom webcam gesture datasets for Vision.

---

## 2. Compute Throughput & Latency Scaling Analysis (`50 MHz` Frozen Core)

### 2.1 Fundamental Throughput Law
One `16×16` tile performs **256 MACs** across **256 clock cycles** (8-bit LFSR sweep):

$$\text{Tile Latency} = \frac{256\text{ cycles}}{50\text{ MHz}} = 5.12\,\mu\text{s} \quad\Longrightarrow\quad \text{Peak Throughput} = \frac{256\text{ MACs}}{5.12\,\mu\text{s}} = \mathbf{50\text{ MMAC/s}}$$

* **PYNQ-Z2 Tier 3 DMA (50 MHz):** `~5.5–6.0 µs` per tile (compute-bound).
* **STM32 ↔ PYNQ-Z2 Stage 2 (`SPI1` @ 5 MHz):** `~100 µs` per tile (~95% SPI I/O-bound, ~5% FPGA compute).

### 2.2 Voice KWS Scaling (Real-Time Budget = `96 ms` Hop)

| KWS Model Architecture | Tiles / Inference | Stage 2 (`5 MHz` SPI) | Tier 3 DMA (`50 MHz`) | Real-Time (`< 96 ms`)? |
| :--- | :---: | :---: | :---: | :---: |
| **Current `KWS_SCIM_16`** (`1×1` only, 16 ch, 96 B) | 65 | `6.5 ms` | `0.36 ms` | ✅ Yes (~7% budget) |
| **+ 3-Segment Temporal Pyramid Pooling** (Begin/Mid/End) | 67 | **`6.7 ms`** | `0.37 ms` | ✅ Yes (`+0.2 ms`!) |
| **Tiled 1D Temporal `k=3` Conv, 32 ch** (~1.5 KB, ~90%+ acc) | ~480 | **`48 ms`** | **`2.6 ms`** | ✅ Yes (`50%` @ 5 MHz; `12 ms` @ 20 MHz) |

**Takeaway:** Voice KWS (and Pillar 6.3 Motor Vibration IMU) has **10×–15× compute headroom** on the frozen chip while staying comfortably real-time.

### 2.3 Vision Scaling (Real-Time Budget = `33 ms` @ 30 FPS / `100 ms` @ 10 FPS)

| Vision Model Architecture | Tiles / Frame | Tier 3 DMA (`50 MHz`) | Est. FPS | Real-Time? |
| :--- | :---: | :---: | :---: | :---: |
| **Current `MicroResNet16`** (`1×1` only, 16 ch, 192 B) | 3,585 | `~20 ms` | ~25–40 FPS | ✅ Live (weak acc) |
| **Strided `3×3` TinyML BNN** (early stride-2: `16×16 → 8×8 → 4×4`, 32–64 ch, ~4 KB) | ~8,064 | **`~44 ms`** | **~15–20 FPS** | ✅ Live (high acc) |
| **Dense CIFAR-10 ResNet-18 BNN** (`3×3` at full `32×32`, 64–128 ch, ~100 KB) | ~200,000 | `~1,024 ms` | ~1 FPS | ❌ Still-image only |

**Takeaway:** Compact strided/depthwise-separable `3×3` Vision fits live at `~15–20 FPS`; heavy full-resolution ResNet-18 vision networks hit our `50 MMAC/s` single-tile compute ceiling (~1 FPS, suitable for still images only).

### 2.4 Commercial CIM Scaling Knobs
1. **Larger Physical Array ($16\times 16 \to 64\times 64$):** `16×` throughput (`800 MMAC/s`) at the same `50 MHz` clock and `256`-cycle latency.
2. **Shorter Bitstream / Lower Activation Precision ($N = 256 \to 64$ or $16$):** `4×–16×` immediate speedup at `< 1%` BNN accuracy loss.
3. **Depthwise-Separable Convolutions:** Splits `3×3` spatial filtering from `1×1` CIM channel mixing, cutting tile count by `~8×`.

---

## 3. TSMC Digital SRAM-CIM (DCIM) Macros vs. `CIMTinyTO` V1 & V2 Trade-Offs

### 3.1 Why TSMC Pivoted from Analog CIM to All-Digital CIM (DCIM)
TSMC Corporate Research (with NTHU, published regularly at **ISSCC**) builds hardened **Digital SRAM-CIM (DCIM)** IP macros at **5nm / 4nm / 3nm** (plus non-volatile **RRAM / MRAM-CIM** at **22nm / 16nm** for ultra-low-power always-on IoT).

At `≤ 5nm`, Analog CIM breaks down because $V_{DD} \approx 0.6\text{–}0.75\text{ V}$ leaves minimal voltage headroom, transistor mismatch/PVT variation corrupts analog bitline sums, and ADCs do not shrink with Moore's Law (dominating 50–80% of macro area/power). TSMC solved this by moving to **All-Digital SRAM-CIM**:
* Each full-custom **6T/8T SRAM bitcell** integrates a local **2T/4T NOR/AND** gate.
* Columns sum row products using a **distributed/interleaved digital adder & compressor tree** (`O(log2 N)` depth, avoiding vertical metal routing congestion and suppressing dynamic switching power $P = \alpha C V^2 f$ automatically when activation bits are `0`), followed by a **shift-and-accumulate** register.

### 3.2 Side-by-Side Comparison: `CIMTinyTO` V1 vs. TSMC DCIM

| Feature | **`CIMTinyTO` V1 (Current Frozen Chip)** | **TSMC 5nm / 4nm / 3nm DCIM Macros (ISSCC)** |
| :--- | :--- | :--- |
| **Process Node** | SkyWater 130nm (open-source PDK) | TSMC 5nm / 4nm / 3nm FinFET / GAA |
| **Weight Storage** | Synthesized standard-cell DFF (~24–28 T/bit) | Full-custom 6T/8T SRAM bitcell (~10× denser) |
| **In-Memory PE** | 2-input `AND` gate | Local 2T/4T `NOR`/`AND` fused into SRAM cell |
| **Column Reduction** | 16-to-5 digital **Wallace tree** + 13-bit acc | Distributed **digital adder/compressor tree** + shift-acc |
| **Activation Encoding** | **Stochastic bit-serial** (256 cycles via LFSR) | **Binary-weighted bit-serial** (4–8 cycles — **32×–64× faster!**) |
| **Precision Support** | 1-bit weights × 8-bit activations | INT4, INT8, and BF16/FP16 |
| **Array Size & Efficiency** | `16×16` (256 bits), `50 MMAC/s` @ 50 MHz | `64 Kb–256 Kb+`, `~100–250+ TOPS/W` (INT4/INT8) |

### 3.3 Binary Bit-Serial vs. Stochastic Bit-Serial (Example: `a = 13 = 8'b0000_1101`, `w = +1`)
* **V1 Stochastic CIM (`256` cycles):** LFSR + comparator produces `~13` ones over `256` cycles; accumulator executes `acc <= acc + delta` → `13`.
* **TSMC-Style Binary Bit-Serial DCIM (`8` cycles, Horner's rule):** Feed raw binary bits MSB→LSB (`0,0,0,0,1,1,0,1`) into the **exact same** 1-bit `AND` PEs and Wallace tree; accumulator shifts left (`<< 1`, zero-gate wiring) and adds:

$$\sum_{i=0}^{15} w_i \cdot a_i \;=\; \sum_{k=0}^{7} 2^k \!\left(\sum_{i=0}^{15} w_i \cdot a_i[k]\right), \qquad \texttt{acc <= (acc << 1) + delta}$$

  * Cycles 7..4 (`0,0,0,0`): `acc = 0` → Cycle 3 (`1`): `1` → Cycle 2 (`1`): `3` → Cycle 1 (`0`): `6` → Cycle 0 (`1`): **`13`** (100% bit-exact in 8 cycles).

### 3.4 Area & Architecture Trade-Offs for a Potential `CIMTinyTO` V2
* **Surprise Result — Same `16×16` Array is *SMALLER* in Binary DCIM:** Removing the 16-channel Galois LFSR + comparator bank saves **128 DFFs + ~300 combinational gates (~15–20% area reduction)** while achieving **32× higher throughput (`1.6 GMAC/s` @ 50 MHz)**, **~32× lower dynamic switching energy**, and **100% bit-exact** math.
* **When Area Increases:** Only if expanding to **multi-bit weights** (e.g., INT4 requires 4× more weight DFFs/ANDs, or spending the freed LFSR area on 2-bit weights) or **larger arrays** (`32×32` ≈ 4× area).
* **Core Signature Difference:** TSMC DCIM uses **zero randomness** (`0` LFSRs) to maximize TOPS/W and TOPS/mm². `CIMTinyTO` V1's signature is **Stochastic Computing** (LFSR bitstreams enabling progressive precision and bit-flip fault tolerance).

---

## 4. Defensible Novelties & Late-2027 Publication Strategy

### 4.1 Concrete Novelties of `CIMTinyTO`
1. **Unified Column-Delta Hybrid ReLU (`Δ = 2·P_col − A`) with Pure 2-Input `AND` PEs:** Computes the shared activation sum $A = \sum a_i$ once centrally and broadcasts it to 16 columns, eliminating XNORs and mode muxes inside PEs (saving `528+` cells to fit `2×2` Tiny Tapeout tiles at ~64.5% density).
2. **Stride-15 Decorrelated Galois LFSR SNG Bank:** Phase-spaced seeds eliminate cross-channel correlation, hitting `< 0.12%` error against ideal integer math.
3. **Fully Open-Source, Synthesizable Standard-Cell SCIM Silicon (`ttsky26d`):** Complete DRC/LVS/STA/GLS-signed-off tapeout proven on live multi-board sensor HIL (`0 LSB` FPGA parity).
4. **Unique Stochastic Capabilities (Pillar 6.4 & Pillar 7):** Dynamic **progressive precision** (sweeping $N \in \{16, 32, 64, 128, 256\}$ cycles at runtime) and **voltage-overscaling / bit-flip fault tolerance** that deterministic binary DCIM cannot offer.

### 4.2 Why `CIMTinyTO` Stands Out on the 6-Level Verification Ladder

| Level | Verification Stage | Where Most AI-for-EDA Papers Stop | `CIMTinyTO` Status |
| :---: | :--- | :--- | :---: |
| **1** | **RTL Behavioral Simulation** (`iverilog` / Verilator / Cocotb) | **~80% stop here** (VerilogEval / RTLLM style) | ✅ Complete (Pillar 2) |
| **2** | **Logic Synthesis** (Yosys) | **~15% stop here** | ✅ Complete (Pillar 3) |
| **3** | **Place & Route + STA + DRC/LVS** (OpenLane 2 / OpenROAD) | Few percent reach clean GDSII | ✅ Complete (Pillars 3–4) |
| **4** | **Post-Route Gate-Level Sim (GLS) + SDF + VCD Power** | Very rare in AI-for-EDA | ✅ Complete (Pillar 5) |
| **5** | **Physical Multi-Board FPGA Co-Emulation** (STM32 + PYNQ-Z2) | Almost none do live sensor HIL | ✅ Complete (Pillar 6) |
| **6** | **Fabricated & Measured Physical Silicon** (`ttsky26d` die) | **< 1–2% of AI-for-EDA papers** | 🔜 June 2027 (Pillar 7) |

### 4.3 Late-2027 Target Venues & Actionable Checklist
* **Traps to Avoid:** Do not compete on raw TOPS/W against TSMC 3nm, do not frame the contribution solely as "AI wrote Verilog," and do not publish toy ML accuracy (`26%` CIFAR-10).
* **Three Publishable Angles:**
  1. **Circuits & Systems (IEEE ISCAS / TCAS-II / OJCAS):** Measured Sky130 standard-cell SCIM silicon (`V_DD`–`f_max` shmoo, mW/inference, progressive-precision accuracy-vs-energy Pareto curves across $N = 16 \dots 256$, and voltage-overscaling fault tolerance).
  2. **Edge-AI Systems / TinyML (TinyML Research Symposium / IEEE ESL):** Multi-modal edge AI (Voice KWS + Motor Vibration IMU + Vision) on one sub-0.1 mm² frozen die with `0-LSB` FPGA-to-ASIC correlation.
  3. **Agentic EDA Methodology (IEEE Design & Test / MLCAD / LAD):** End-to-end human-in-the-loop spec-to-measured-silicon forensics (Holes #1–#11, STA/GLS sign-off, board-level CDC/RC fixes).
* **Priority Actions Before Late 2027:**
  1. **Boost Pillar 6.2 & 6.3 Accuracy:** Upgrade KWS (3-Segment Temporal Pyramid Pooling / tiled `k=3` temporal convs) and design Pillar 6.3 Motor Vibration for `> 90%` real-sensor accuracy on the frozen core.
  2. **Rigorous Pillar 6.4 Stochastic Study:** Quantify LFSR seed decorrelation, early-stop progressive precision ($N = 16 \dots 256$), and bit-flip fault injection.
  3. **Publication-Grade Pillar 7 Bring-Up (June 2027):** Capture die micrograph, Korad `V_DD`–`f_max` shmoo, measured mW, and oscilloscope/logic-analyzer waveforms comparing FPGA co-emulation vs. physical silicon.
