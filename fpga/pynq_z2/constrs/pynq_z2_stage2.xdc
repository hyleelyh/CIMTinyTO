# ============================================================================
# Constraints: pynq_z2_stage2.xdc
# Project: CIMTinyTO PYNQ-Z2 (Zynq-7020) Stage 2 Multi-Board Co-Emulation
# Target Device: AMD Xilinx XC7Z020CLG400-1
# All pin assignments verified against FeasibilityStudy/TUL_PYNQ_Schematic_R12.pdf
# (Sheets 3 & 11) and UM2839 Rev 4 (Table 27, p. 35).
# ============================================================================

# ----------------------------------------------------------------------------
# PMOD A (Header JA, Bank 34, +3.3V LVCMOS, 200-ohm series protection R1-R8)
# ----------------------------------------------------------------------------
set_property -dict { PACKAGE_PIN Y18  IOSTANDARD LVCMOS33  PULLUP true   } [get_ports { spi_cs_n  }]; # JA1_P (Pin 1) <- STM32 PA4
set_property -dict { PACKAGE_PIN Y19  IOSTANDARD LVCMOS33  PULLDOWN true } [get_ports { spi_mosi  }]; # JA1_N (Pin 2) <- STM32 PE15
set_property -dict { PACKAGE_PIN Y16  IOSTANDARD LVCMOS33                 } [get_ports { spi_miso  }]; # JA2_P (Pin 3) -> STM32 PE14
set_property -dict { PACKAGE_PIN Y17  IOSTANDARD LVCMOS33  PULLDOWN true } [get_ports { spi_sck   }]; # JA2_N (Pin 4) <- STM32 PE13
set_property -dict { PACKAGE_PIN U18  IOSTANDARD LVCMOS33                 } [get_ports { core_busy }]; # JA3_P (Pin 7) -> STM32 PE4
set_property -dict { PACKAGE_PIN U19  IOSTANDARD LVCMOS33  PULLUP true   } [get_ports { ext_rst_n }]; # JA3_N (Pin 8) <- STM32 PG7

# ----------------------------------------------------------------------------
# PMOD B (Header JB, Bank 34, +3.3V LVCMOS) - Logic Analyzer Snooping
# ----------------------------------------------------------------------------
set_property -dict { PACKAGE_PIN W14  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[0] }]; # JB1_P (Pin 1) - sck_sync
set_property -dict { PACKAGE_PIN Y14  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[1] }]; # JB1_N (Pin 2) - cs_active
set_property -dict { PACKAGE_PIN T11  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[2] }]; # JB2_P (Pin 3) - bridge_busy
set_property -dict { PACKAGE_PIN T10  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[3] }]; # JB2_N (Pin 4) - core_done
set_property -dict { PACKAGE_PIN V16  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[4] }]; # JB3_P (Pin 7) - w_shift_en
set_property -dict { PACKAGE_PIN W16  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[5] }]; # JB3_N (Pin 8) - wr_act
set_property -dict { PACKAGE_PIN V12  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[6] }]; # JB4_P (Pin 9) - ctrl_strobe
set_property -dict { PACKAGE_PIN W13  IOSTANDARD LVCMOS33 } [get_ports { pmod_b[7] }]; # JB4_N (Pin 10) - core_overflow

# ----------------------------------------------------------------------------
# PYNQ-Z2 On-Board User LEDs (LED0 - LED3)
# ----------------------------------------------------------------------------
set_property -dict { PACKAGE_PIN R14  IOSTANDARD LVCMOS33 } [get_ports { led[0] }]; # LED0 - 50 MHz heartbeat
set_property -dict { PACKAGE_PIN P14  IOSTANDARD LVCMOS33 } [get_ports { led[1] }]; # LED1 - SPI activity
set_property -dict { PACKAGE_PIN N16  IOSTANDARD LVCMOS33 } [get_ports { led[2] }]; # LED2 - SCIM compute activity
set_property -dict { PACKAGE_PIN M14  IOSTANDARD LVCMOS33 } [get_ports { led[3] }]; # LED3 - Overflow / ext_rst_n active

# ----------------------------------------------------------------------------
# Timing Exceptions: Async External PMOD Inputs Captured by ASYNC_REG 2-FF CDC
# ----------------------------------------------------------------------------
set_false_path -from [get_ports {spi_cs_n spi_mosi spi_sck ext_rst_n}]
set_false_path -to   [get_ports {spi_miso core_busy pmod_b[*] led[*]}]
