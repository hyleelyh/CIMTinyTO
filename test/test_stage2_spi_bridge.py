"""
test_stage2_spi_bridge.py — Automated Regression Suite for Stage 2 FPGA Co-Emulation.

Verifies:
  1. Bit-exact 0 LSB Icarus Verilog co-simulation of spi_to_tt_bridge.v + frozen tt_um_scim_core.v.
  2. Cycle-accurate Python SCIMRTLGoldenModel parity against Icarus RTL outputs.
  3. Validity of synthesized PYNQ-Z2 Stage 2 bitstream, hardware handoff (.hwh), and Jupyter notebook.
"""

import json
import os
import subprocess
import tempfile

from scripts.test_stage2_fpga_parity import self_check_model


def test_stage2_spi_bridge_iverilog_0lsb():
    """Compile and execute tb_spi_to_tt_bridge.v against frozen src/*.v."""
    with tempfile.TemporaryDirectory() as tmpdir:
        vvp_path = os.path.join(tmpdir, "tb_spi_bridge.vvp")
        rtl_files = [
            "test/tb_spi_to_tt_bridge.v",
            "fpga/pynq_z2/rtl/spi_to_tt_bridge.v",
            "src/tt_um_scim_core.v",
            "src/lfsr8_galois.v",
            "src/scim_sng_bank.v",
            "src/scim_pe.v",
            "src/scim_compressor_42.v",
            "src/scim_wallace_tree.v",
            "src/scim_accumulator.v",
            "src/scim_weight_mem.v",
        ]
        subprocess.run(
            ["iverilog", "-g2005", "-Wall", "-o", vvp_path, *rtl_files],
            check=True,
            capture_output=True,
            text=True,
        )
        res = subprocess.run(
            ["vvp", vvp_path],
            check=True,
            capture_output=True,
            text=True,
        )
        assert "ALL STAGE 2 SPI BRIDGE TESTS PASSED (0 LSB ERROR)" in res.stdout


def test_stage2_rtl_golden_model_self_check():
    """Verify SCIMRTLGoldenModel matches RTL outputs bit-for-bit across all 3 smoke cases."""
    assert self_check_model() == 0


def test_stage2_overlay_artifacts_valid():
    """Verify Vivado PYNQ-Z2 Stage 2 overlay deliverables and Jupyter notebook."""
    bit_path = "fpga/pynq_z2/overlay/scim_pynq_stage2.bit"
    hwh_path = "fpga/pynq_z2/overlay/scim_pynq_stage2.hwh"
    nb_path = "fpga/pynq_z2/jupyter/stage2_co_emulation_overlay.ipynb"

    assert os.path.getsize(bit_path) > 1_000_000, "Stage 2 bitstream missing or too small"
    assert os.path.getsize(hwh_path) > 10_000, "Stage 2 .hwh missing or too small"

    with open(nb_path, "r") as f:
        nb = json.load(f)
    assert len(nb.get("cells", [])) >= 3, "Stage 2 notebook missing expected cells"
