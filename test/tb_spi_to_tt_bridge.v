// ============================================================================
// Testbench: tb_spi_to_tt_bridge.v
// Self-checking testbench verifying Stage 2 SPI Mode 0 Slave Bridge + CDC
// synchronizers against frozen tt_um_scim_core.v with asynchronous 10 MHz SPI.
// ============================================================================

`timescale 1ns/1ps

module tb_spi_to_tt_bridge;

    // 50 MHz PL Clock (Period = 20 ns)
    reg clk = 1'b0;
    always #10 clk = ~clk;

    reg         rst_n       = 1'b0;
    reg         spi_cs_n_i  = 1'b1;
    reg         spi_mosi_i  = 1'b0;
    wire        spi_miso_o;
    reg         spi_sck_i   = 1'b0;
    wire        core_busy_o;
    reg         ext_rst_n_i = 1'b1;

    wire [7:0]  last_cmd_o;
    wire [7:0]  status_flags_o;
    wire [31:0] spi_frame_cnt_o;
    wire [31:0] weight_load_cnt_o;
    wire [31:0] compute_cnt_o;
    wire [31:0] last_acc_0_1_o;
    wire [31:0] last_acc_2_3_o;
    wire [7:0]  pmod_b_snoop_o;
    wire [3:0]  led_o;

    spi_to_tt_bridge dut (
        .clk               (clk),
        .rst_n             (rst_n),
        .spi_cs_n_i        (spi_cs_n_i),
        .spi_mosi_i        (spi_mosi_i),
        .spi_miso_o        (spi_miso_o),
        .spi_sck_i         (spi_sck_i),
        .core_busy_o       (core_busy_o),
        .ext_rst_n_i       (ext_rst_n_i),
        .last_cmd_o        (last_cmd_o),
        .status_flags_o    (status_flags_o),
        .spi_frame_cnt_o   (spi_frame_cnt_o),
        .weight_load_cnt_o (weight_load_cnt_o),
        .compute_cnt_o     (compute_cnt_o),
        .last_acc_0_1_o    (last_acc_0_1_o),
        .last_acc_2_3_o    (last_acc_2_3_o),
        .pmod_b_snoop_o    (pmod_b_snoop_o),
        .led_o             (led_o)
    );

    // Scratch buffers for SPI transactions
    reg [7:0] rx_buf [0:39];
    reg [7:0] w_bytes [0:31];
    reg [7:0] act_bytes [0:15];
    integer i;
    integer err_cnt = 0;

    // 10 MHz SPI Mode 0 Byte Transfer Task (100 ns per bit, CPOL=0, CPHA=0)
    task spi_xfer_byte;
        input  [7:0] tx_b;
        output [7:0] rx_b;
        integer b;
        begin
            rx_b = 8'h00;
            for (b = 7; b >= 0; b = b - 1) begin
                spi_mosi_i = tx_b[b];
                #50; // Half period LOW (50 ns)
                spi_sck_i = 1'b1;
                rx_b[b] = spi_miso_o; // Sample MISO on SCK rising edge (Mode 0)
                #50; // Half period HIGH (50 ns)
                spi_sck_i = 1'b0;
            end
        end
    endtask

    task spi_ping;
        reg [7:0] dummy;
        begin
            spi_cs_n_i = 1'b0;
            #80; // STM32 software CS setup time before first SCK edge
            spi_xfer_byte(8'h04, rx_buf[0]);
            spi_xfer_byte(8'h00, rx_buf[1]);
            spi_xfer_byte(8'h00, rx_buf[2]);
            spi_xfer_byte(8'h00, rx_buf[3]);
            spi_xfer_byte(8'h00, rx_buf[4]);
            #80;
            spi_cs_n_i = 1'b1;
            #120;
            if (rx_buf[1] !== 8'h5A || rx_buf[2] !== 8'hC1 ||
                rx_buf[3] !== 8'h16 || rx_buf[4] !== 8'h02) begin
                $display("FAIL PING_WHOAMI: got %02X %02X %02X %02X (expected 5A C1 16 02)",
                         rx_buf[1], rx_buf[2], rx_buf[3], rx_buf[4]);
                err_cnt = err_cnt + 1;
            end else begin
                $display("PASS PING_WHOAMI: 5A C1 16 02 (STATUS=0x%02X)", rx_buf[0]);
            end
        end
    endtask

    task spi_load_weights;
        integer k;
        reg [7:0] junk;
        begin
            spi_cs_n_i = 1'b0;
            #80;
            spi_xfer_byte(8'h01, junk);
            for (k = 0; k < 32; k = k + 1) begin
                spi_xfer_byte(w_bytes[k], junk);
            end
            #80;
            spi_cs_n_i = 1'b1;
            #120;
        end
    endtask

    task spi_compute_and_verify;
        input [7:0] cmd_byte;
        input [255:0] label;
        integer k;
        reg [7:0] junk;
        reg signed [15:0] spi_y;
        reg signed [12:0] rtl_y;
        reg signed [15:0] rtl_y_sext;
        integer wait_cycles;
        begin
            // 1. Send 17-byte compute frame (CMD + 16 activations)
            spi_cs_n_i = 1'b0;
            #80;
            spi_xfer_byte(cmd_byte, junk);
            for (k = 0; k < 16; k = k + 1) begin
                spi_xfer_byte(act_bytes[k], junk);
            end
            #80;
            spi_cs_n_i = 1'b1;

            // 2. Wait for core_busy_o to go HIGH (pending/compute) then drop LOW (cached!)
            wait_cycles = 0;
            while (!core_busy_o && wait_cycles < 200) begin
                @(posedge clk);
                wait_cycles = wait_cycles + 1;
            end
            wait_cycles = 0;
            while (core_busy_o && wait_cycles < 2000) begin
                @(posedge clk);
                wait_cycles = wait_cycles + 1;
            end
            if (core_busy_o) begin
                $display("FAIL %0s: core_busy_o stayed HIGH!", label);
                err_cnt = err_cnt + 1;
            end
            #100;

            // 3. Read all 32 result bytes via CMD 0x03
            spi_cs_n_i = 1'b0;
            #80;
            spi_xfer_byte(8'h03, rx_buf[0]);
            for (k = 0; k < 32; k = k + 1) begin
                spi_xfer_byte(8'h00, rx_buf[1 + k]);
            end
            #80;
            spi_cs_n_i = 1'b1;
            #120;

            // 4. Bit-exact 0 LSB comparison against internal tt_um_scim_core.acc_val[0..15]
            for (k = 0; k < 16; k = k + 1) begin
                spi_y = $signed({rx_buf[1 + 2*k], rx_buf[2 + 2*k]});
                // Read directly from generated accumulator hierarchy inside frozen core
                case (k)
                    0:  rtl_y = dut.u_scim_core.gen_accumulators[0].u_acc.acc_val;
                    1:  rtl_y = dut.u_scim_core.gen_accumulators[1].u_acc.acc_val;
                    2:  rtl_y = dut.u_scim_core.gen_accumulators[2].u_acc.acc_val;
                    3:  rtl_y = dut.u_scim_core.gen_accumulators[3].u_acc.acc_val;
                    4:  rtl_y = dut.u_scim_core.gen_accumulators[4].u_acc.acc_val;
                    5:  rtl_y = dut.u_scim_core.gen_accumulators[5].u_acc.acc_val;
                    6:  rtl_y = dut.u_scim_core.gen_accumulators[6].u_acc.acc_val;
                    7:  rtl_y = dut.u_scim_core.gen_accumulators[7].u_acc.acc_val;
                    8:  rtl_y = dut.u_scim_core.gen_accumulators[8].u_acc.acc_val;
                    9:  rtl_y = dut.u_scim_core.gen_accumulators[9].u_acc.acc_val;
                    10: rtl_y = dut.u_scim_core.gen_accumulators[10].u_acc.acc_val;
                    11: rtl_y = dut.u_scim_core.gen_accumulators[11].u_acc.acc_val;
                    12: rtl_y = dut.u_scim_core.gen_accumulators[12].u_acc.acc_val;
                    13: rtl_y = dut.u_scim_core.gen_accumulators[13].u_acc.acc_val;
                    14: rtl_y = dut.u_scim_core.gen_accumulators[14].u_acc.acc_val;
                    15: rtl_y = dut.u_scim_core.gen_accumulators[15].u_acc.acc_val;
                    default: rtl_y = 13'sd0;
                endcase
                rtl_y_sext = {{3{rtl_y[12]}}, rtl_y};
                if (spi_y !== rtl_y_sext) begin
                    $display("FAIL %0s ch[%0d]: SPI=%0d (0x%04X), RTL=%0d (0x%04X)",
                             label, k, spi_y, spi_y, rtl_y_sext, rtl_y_sext);
                    err_cnt = err_cnt + 1;
                end
            end
            $display("PASS %0s: ch0=%0d ch1=%0d ch2=%0d ch3=%0d (0 LSB mismatch)",
                     label,
                     $signed({rx_buf[1], rx_buf[2]}),
                     $signed({rx_buf[3], rx_buf[4]}),
                     $signed({rx_buf[5], rx_buf[6]}),
                     $signed({rx_buf[7], rx_buf[8]}));
        end
    endtask

    initial begin
        if ($test$plusargs("dump_vcd")) begin
            $dumpfile("/tmp/stage2_spi_bridge.vcd");
            $dumpvars(0, tb_spi_to_tt_bridge);
        end

        // Initial asynchronous phase offset relative to 50 MHz clock
        #103;
        rst_n = 1'b1;
        #207; // Wait for internal 2-stage reset synchronizer release

        // Test 1: PING_WHOAMI
        spi_ping;

        // Test 2: All +1 weights (0xFF) & uniform 128 activations in Mode 1 (Hybrid ReLU)
        for (i = 0; i < 32; i = i + 1) w_bytes[i] = 8'hFF;
        for (i = 0; i < 16; i = i + 1) act_bytes[i] = 8'd128;
        spi_load_weights;
        spi_compute_and_verify(8'h02, "MODE1_ALL_POS_128");

        // Verify AXI telemetry Y0, Y1 match SPI readout
        if (last_acc_0_1_o !== {rx_buf[3], rx_buf[4], rx_buf[1], rx_buf[2]}) begin
            $display("FAIL AXI REG_LAST_ACC_0_1 mismatch: 0x%08X", last_acc_0_1_o);
            err_cnt = err_cnt + 1;
        end

        // Test 3: Checkerboard +1/-1 weights (0xAA55) & ramp activations in Mode 1 (tests negative sign-ext!)
        for (i = 0; i < 32; i = i + 1) w_bytes[i] = (i[0]) ? 8'h55 : 8'hAA;
        for (i = 0; i < 16; i = i + 1) act_bytes[i] = (i * 16) + 7;
        spi_load_weights;
        spi_compute_and_verify(8'h02, "MODE1_CHECKERBOARD");

        // Test 4: Mode 0 (Unipolar) with even channels active
        for (i = 0; i < 32; i = i + 1) w_bytes[i] = 8'hFF;
        for (i = 0; i < 16; i = i + 1) act_bytes[i] = (i[0] == 1'b0) ? 8'd200 : 8'd0;
        spi_load_weights;
        spi_compute_and_verify(8'h05, "MODE0_UNIPOLAR_EVEN");

        // Test 5: External ext_rst_n_i reset pulse recovery
        ext_rst_n_i = 1'b0;
        #250;
        ext_rst_n_i = 1'b1;
        #250;
        spi_ping;

        if (err_cnt == 0) begin
            $display("=== ALL STAGE 2 SPI BRIDGE TESTS PASSED (0 LSB ERROR) ===");
            $finish;
        end else begin
            $display("=== STAGE 2 SPI BRIDGE TESTS FAILED: %0d errors ===", err_cnt);
            $fatal(1, "Verification failed");
        end
    end

endmodule
