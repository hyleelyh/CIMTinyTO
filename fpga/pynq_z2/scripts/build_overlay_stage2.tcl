# ============================================================================
# Script: build_overlay_stage2.tcl
# Project: CIMTinyTO PYNQ-Z2 (Zynq-7020) Stage 2 Multi-Board Co-Emulation
# Standard: AMD Xilinx Vivado Batch Tcl Flow
# Output: scim_pynq_stage2.bit and scim_pynq_stage2.hwh ready for PYNQ Overlay
# ============================================================================

set script_dir  [file dirname [file normalize [info script]]]
set pynq_dir    [file normalize "$script_dir/.."]
set proj_root   [file normalize "$pynq_dir/../.."]
set build_dir   "$pynq_dir/build_stage2"
set overlay_dir "$pynq_dir/overlay"

file mkdir $overlay_dir
file mkdir $build_dir

set project_name "scim_pynq_stage2"
set bd_name      "scim_stage2_bd"
set top_entity   "${bd_name}_wrapper"
set target_part  "xc7z020clg400-1"

puts "================================================================="
puts " Starting CIMTinyTO PYNQ-Z2 Stage 2 Overlay Build Flow"
puts " Target Part:      $target_part"
puts " Project Root:     $proj_root"
puts " Build Dir:        $build_dir"
puts " Overlay Output:   $overlay_dir"
puts "================================================================="

# 1. Create Project
create_project -force $project_name $build_dir -part $target_part

# 2. Add Stage 2 Bridge + Wrapper + Frozen Core ASIC RTL Files (Read-Only)
add_files "$pynq_dir/rtl/spi_to_tt_bridge.v"
add_files "$pynq_dir/rtl/tt_scim_stage2_wrapper.v"
add_files "$proj_root/src/tt_um_scim_core.v"
add_files "$proj_root/src/lfsr8_galois.v"
add_files "$proj_root/src/scim_sng_bank.v"
add_files "$proj_root/src/scim_pe.v"
add_files "$proj_root/src/scim_compressor_42.v"
add_files "$proj_root/src/scim_wallace_tree.v"
add_files "$proj_root/src/scim_accumulator.v"
add_files "$proj_root/src/scim_weight_mem.v"
update_compile_order -fileset sources_1

# 3. Add Schematic-Verified Constraints
add_files -fileset constrs_1 "$pynq_dir/constrs/pynq_z2_stage2.xdc"

# 4. Construct Block Design
puts "\n>>> \[1/5\] Constructing Block Design ($bd_name)..."
create_bd_design $bd_name

set scim_cell [create_bd_cell -type module -reference tt_scim_stage2_wrapper scim_stage2_0]
set ps7       [create_bd_cell -type ip -vlnv xilinx.com:ip:processing_system7:* ps7]

# Configure PS7: 50 MHz FCLK0, M_AXI_GP0 enabled
set_property -dict [list \
    CONFIG.PCW_USE_M_AXI_GP0 {1} \
    CONFIG.PCW_FPGA0_PERIPHERAL_FREQMHZ {50.0} \
] $ps7

# Connect AXI4-Lite slave to PS7 master
apply_bd_automation -rule xilinx.com:bd_rule:axi4 -config {Master "/ps7/M_AXI_GP0" Clk "Auto"} [get_bd_intf_pins scim_stage2_0/s_axi]

# Break out external PMOD A SPI, PMOD B Snooping, and Board LEDs with exact XDC names
make_bd_pins_external [get_bd_pins scim_stage2_0/spi_cs_n]  -name "spi_cs_n"
make_bd_pins_external [get_bd_pins scim_stage2_0/spi_mosi]  -name "spi_mosi"
make_bd_pins_external [get_bd_pins scim_stage2_0/spi_miso]  -name "spi_miso"
make_bd_pins_external [get_bd_pins scim_stage2_0/spi_sck]   -name "spi_sck"
make_bd_pins_external [get_bd_pins scim_stage2_0/core_busy] -name "core_busy"
make_bd_pins_external [get_bd_pins scim_stage2_0/ext_rst_n] -name "ext_rst_n"
make_bd_pins_external [get_bd_pins scim_stage2_0/pmod_b]    -name "pmod_b"
make_bd_pins_external [get_bd_pins scim_stage2_0/led]       -name "led"

assign_bd_address
validate_bd_design
save_bd_design

# 5. Generate Block Design Targets & Top Wrapper
puts "\n>>> \[2/5\] Generating Block Design Targets & Top Wrapper..."
set_property synth_checkpoint_mode None [get_files ${bd_name}.bd]
generate_target all [get_files ${bd_name}.bd] -force

set wrapper_path [make_wrapper -files [get_files ${bd_name}.bd] -top]
add_files -norecurse $wrapper_path
set_property top $top_entity [current_fileset]
update_compile_order -fileset sources_1

# 6. Launch Synthesis and Implementation Flow
puts "\n>>> \[3/5\] Launching Synthesis, Placement & Routing (impl_1)..."
launch_runs impl_1 -to_step write_bitstream -jobs 8
wait_on_run impl_1

set run_status [get_property STATUS [get_runs impl_1]]
puts "Implementation Run Status: $run_status"

if {[get_property PROGRESS [get_runs impl_1]] != "100%"} {
    puts "ERROR: Implementation flow did not complete successfully!"
    exit 1
}

# 7. Generate Timing & Utilization Reports
puts "\n>>> \[4/5\] Extracting Physical Sign-Off Reports..."
open_run impl_1
report_utilization -file "$overlay_dir/utilization_stage2.rpt"
report_timing_summary -file "$overlay_dir/timing_summary_stage2.rpt"

# 8. Export Bitstream & Hardware Handoff (.hwh)
puts "\n>>> \[5/5\] Exporting Deliverables to $overlay_dir..."
set bit_file [glob -nocomplain "$build_dir/$project_name.runs/impl_1/$top_entity.bit"]
set hwh_file [glob -nocomplain "$build_dir/$project_name.gen/sources_1/bd/$bd_name/hw_handoff/${bd_name}.hwh"]

if {[file exists $bit_file]} {
    file copy -force $bit_file "$overlay_dir/scim_pynq_stage2.bit"
    puts " Exported Bitstream: $overlay_dir/scim_pynq_stage2.bit"
} else {
    puts "ERROR: Bitstream file not found at $bit_file"
    exit 1
}

if {[file exists $hwh_file]} {
    file copy -force $hwh_file "$overlay_dir/scim_pynq_stage2.hwh"
    puts " Exported HWH:       $overlay_dir/scim_pynq_stage2.hwh"
} else {
    puts "ERROR: Hardware handoff file not found at $hwh_file"
    exit 1
}

close_project

puts "\n================================================================="
puts " PYNQ-Z2 STAGE 2 OVERLAY BUILD COMPLETED SUCCESSFULLY!"
puts " Output Bitstream: $overlay_dir/scim_pynq_stage2.bit"
puts " Output Handoff:   $overlay_dir/scim_pynq_stage2.hwh"
puts "================================================================="
