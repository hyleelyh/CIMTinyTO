# AGENTS.md — Stochastic & Digital CIM (CIMTinyTO) Configuration

## Project Core Goal
Design, verify, synthesize, and validate an open-source standard-cell **Stochastic Compute-in-Memory (SCIM)** and **Digital Compute-in-Memory (DCIM)** accelerator macro targeted for Tiny Tapeout shuttles (SkyWater 130nm / IHP SG13G2).

The system integrates:
1. **Mathematical Golden Model:** Python/NumPy simulation of stochastic number generators (SNGs), unipolar/bipolar/hybrid multiplication, and 12-bit accumulator precision.
2. **Standard-Cell RTL & Verification:** Parameterized Verilog core + Cocotb / Icarus Verilog regression testbenches.
3. **Physical ASIC Flow:** OpenLane 2 / OpenROAD push-button synthesis, CTS, placement, routing, and DRC/LVS physical sign-off.
4. **Multi-Tier Hardware Bring-Up:** Tiny Tapeout RP2040/RP2350 carrier board (Level 1) and PYNQ-Z2 FPGA PMOD testbench at $50\text{–}100+\text{ MHz}$ (Level 2) running an end-to-end Micro-ResNet inference demonstration.

---

## Operating Rules & Workflow Expectations

### 1. Pedagogical Chip Design Directive (CRITICAL LEARNING GOAL)
The primary user goal is to **learn every essential perspective of ASIC/chip design**. Every step of the implementation MUST be accompanied by clear, in-depth educational explanations:
* **The "Why" & Silicon Realities:** For every module or circuit choice, explain the underlying IC fundamentals (e.g., dynamic switching power $P = C V^2 f$, clock skew, setup/hold timing margin, metastability, transistor counts, routing track congestion).
* **Trade-Off Analysis:** Contrast the chosen approach against industry alternatives (e.g., Wallace tree compressor vs. ripple adder, standard-cell DFF vs. 6T SRAM, edge-triggered flip-flop vs. level-sensitive latch).
* **Traps & Guardrails:** Highlight common failure modes that pass functional simulation but fail on physical silicon (unintended latches, race conditions, floating buses, hold-time violations across PVT corners).
* **Clear Conceptual Visuals:** Use text/ASCII diagrams and mathematical formulations so microarchitectural concepts are visually and intuitively understood before diving into raw Verilog or Python code.

### 2. Bi-Directional State Synchronization (CRITICAL)
Whenever an agent executes a workflow, implements code, modifies architecture, or conducts a **substantive side-question, technical Q&A, or strategic discussion** (e.g., foundry/macro comparisons, model performance diagnostics, publication plans, or project-wide roadmap decisions), it MUST execute the following sync steps prior to job termination / session wrap-up:

* **Persist Side-Question Discussions & Decisions (`docs/`):**
  - Do NOT leave important project discussions trapped in machine-local chat transcripts. Distill substantive Q&A conclusions, trade-off tables, benchmarks, and decisions into a dedicated or topic-relevant Markdown file under `docs/` (for example, `docs/notes_<topic>.md` or the active walkthrough doc) so they sync across Desktop PC (`juliusli`) and Laptop (`juliusli-MSI`).
  - Trivial one-off factual lookups with no project impact do not require a commit, whereas any discussion producing project-level insights, comparisons, or decisions MUST be documented and committed.

* **Update `PROGRESS.md`** at the project root with the following structure:
  ```markdown
  ## Last Execution Run: [YYYY-MM-DD HH:MM]
  ### [Built]
  - List of created or modified files.
  
  ### [Architecture Decisions]
  - Technical rationale, mathematical formulations, or design trade-offs.
  
  ### [Current Pipeline State]
  - What is functional vs. what requires testing or further implementation.
  
  ### [Next Steps]
  - Immediate logical deliverables for the next run.
  ```

* **Update `HANDOFF.md`** with machine session info, active branch, and sync status for seamless PC $\leftrightarrow$ Laptop switching.

* **Git Commit Standard & Strict CI Guardrail:** Produce concise, descriptive commit messages following Conventional Commits (e.g., `feat(scim): implement parameterized XNOR PE array [skip ci]`).
  - **MANDATORY `[skip ci]` DEFAULT:** All commit messages MUST include `[skip ci]` by default. Under NO circumstances should GitHub Actions CI workflows be triggered automatically on push.
  - **EXPLICIT OPT-IN ONLY:** CI workflows may ONLY be triggered if the user explicitly and unambiguously asks to run CI (e.g., "Run CI", "Trigger GDS build on CI"). This protects GitHub Actions runner quotas and avoids unwanted runs or cancellation marks in project history.

### 3. Strict Single-Pillar Session Scope Directive (CRITICAL)
To maintain laser focus, clean context windows, and modular verification boundaries across the 7 ASIC Tapeout Pillars:
* **One Pillar / Sub-Pillar Per Chat Session:** Each conversation session MUST focus strictly on ONE Pillar or Sub-Pillar. Under Pillar 6 (Pre-Silicon Emulation & Software Development, spanning October 2026 to June 2027), each application sprint (Pillar 6.0 Baseline Handshake, Pillar 6.1 Micro-ResNet, Pillar 6.2 Voice KWS, Pillar 6.3 Vibration, Pillar 6.4 Shuffling Study) MUST run in its **own dedicated, fresh chat session**. Implementing or transitioning between multiple Pillars/Sub-Pillars within the same chat is **strictly forbidden**.
* **Timeline Context:** Tiny Tapeout shuttle deadline is end of November 2026; physical packaged silicon delivery is ~June 2027. All work from October 2026 through June 2027 resides within **Pillar 6** (emulation, software drivers, edge AI pipelines). **Pillar 7** (physical post-silicon chip bring-up) begins strictly in June 2027 upon physical hardware delivery.
* **Session Conclusion & Handoff:** Once all verification targets and deliverables of the current Pillar/Sub-Pillar are signed off:
  1. Synchronize state to `PROGRESS.md` and `HANDOFF.md`.
  2. Commit and push all changes with a Conventional Commit (`[skip ci]`).
  3. Close out the chat session by summarizing the achievements and instructing the user to open a **fresh chat session** for the next Sub-Pillar.
* **Scope Guard:** If a user or prompt attempts to advance to the next Pillar/Sub-Pillar within an existing session, the agent must decline to proceed in that chat and direct the user to launch a new chat.

### 4. Mandatory Pedagogical Implementation Planning Mandate (CRITICAL)
To protect the user's primary goal of learning every perspective of ASIC, FPGA, and embedded software design:
* **Zero Premature Implementation:** When beginning a new feature, pillar, subsystem, or non-trivial task, the agent **MUST NOT** jump straight into implementing code, testbenches, and drivers in a single turn.
* **Implementation Plan Artifact First:** The agent MUST FIRST author a structured, educational **Implementation Plan** as an interactive Markdown Artifact (`RequestFeedback: true`) following `.agents/skills/pedagogical-implementation-planning/SKILL.md`.
* **Explicit User Approval Gate:** The agent MUST STOP and yield execution back to the user after presenting the plan. The user must review, ask questions, adjust trade-offs, and explicitly approve the plan before ANY code or RTL implementation begins.
* **Paced, Milestone-by-Milestone Execution:** Once approved, the agent executes one milestone at a time, providing deep educational commentary, verification commands, and inspection checkpoints at every step.

---

## Code Standards & Tech Stack
* **Languages:** Verilog (IEEE 1364-2001 / 2005), Python 3.11+, Cocotb
* **Target EDA Tools:** Icarus Verilog (`iverilog`), GTKWave / Surfer, Verilator (lint), Yosys, OpenLane 2 / OpenROAD, Magic, Netgen, KLayout
* **Target Platforms:** Tiny Tapeout (Sky130 / IHP SG13G2), RP2040 / RP2350 Carrier Board, PYNQ-Z2 FPGA (Xilinx Zynq-7020)

---

## Hardware Guardrails & Silicon Rules
1. **Immutability of Top-Level Wrapper:** `src/tt_um_*.v` port names and bit widths must never be modified. All custom core logic lives inside modular submodules under `src/`.
2. **Strict Synchronous Discipline:** All flip-flops clocked on `posedge clk` with synchronous active-low reset (`rst_n`). No internal clock gating logic without glitch-free integrated clock gating (ICG) cells. No internal clock dividers.
3. **No Unintended Latches:** Fully specify all `if-else` branches and `case` default statements in combinatorial `always @(*)` blocks.
4. **No Internal Tri-States:** Tri-state drivers (`z`) are forbidden in internal logic and only permitted on external bidirectional I/O pads (`uio_oe`).
5. **EDA Log Hygiene:** Filter raw EDA logs through compact parser scripts under `scripts/` to keep outputs under 40 lines.

---

## User Laboratory Hardware Fleet & Bring-Up Platforms
The user maintains a dedicated benchtop and embedded development laboratory for testing, emulating, and characterizing the CIMTinyTO ASIC. Detailed specifications, pinouts, and electrical safety rules are recorded in `.agents/skills/lab-hardware-inventory/SKILL.md`:
* **Workstation Roles in Emulation & Bring-Up:**
  * **Desktop PC (`juliusli`):** Primary bring-up platform for Pillar 6 hardware execution (collocated with Korad supply, PYNQ-Z2, DE10-Lite, analyzer; higher performance, more ports/outlets).
  * **Laptop (`juliusli-MSI`):** Reviewing, planning, study, and learning. Testing/debugging on the laptop occurs only when the user explicitly calls it out.
* **Bench Power:** Korad KA3005P linear programmable DC supply (current-limited at $120\text{ mA}$ for safe Day-1 bring-up).
* **FPGA Platforms (3.3V):** PYNQ-Z2 (Xilinx Zynq-7020) for automated Jupyter regressions; Terasic DE10-Lite (Intel MAX 10) for tactile/hex monitoring.
* **Embedded & Sensor Platforms (3.3V):** STM32 B-U585I-IOT02A (vibration IMU + dual digital mics); Raspberry Pi 5 (live camera vision); SiFive HiFive 1 (RISC-V coprocessor).
* **Automotive Telemetry:** OBDLink LX (Bluetooth 3.0 CAN scanner) running with external battery isolation.
* **Electrical Safety Guardrail:** Arduino Uno R3 outputs $+5.0\text{V}$ and MUST NEVER be connected without bidirectional 3.3V level shifters.

---

## Workspace Structure
```plaintext
├── AGENTS.md               <- System directive & pedagogical guidelines
├── PROGRESS.md             <- Living state summary updated by Antigravity
├── HANDOFF.md              <- Session handoff between PC and Laptop
├── FeasibilityStudy/       <- Initial feasibility reports & literature
├── docs/                   <- Architectural specs and design notes
├── model/                  <- Python golden reference models (sim_scim.py)
├── src/                    <- Verilog RTL source files (scim_pe_array, accumulators, etc.)
├── test/                   <- Cocotb testbenches and verification scripts
├── scripts/                <- EDA output parsers for log hygiene
└── fpga/                   <- PYNQ-Z2 testbench overlays and Jupyter notebooks
```
