// ============================================================================
// Module: spi_to_tt_bridge
// Project: CIMTinyTO (Stochastic & Digital Compute-in-Memory Accelerator)
// Target: Xilinx Zynq-7020 (PYNQ-Z2 FPGA) - Stage 2 Multi-Board Co-Emulation
// Standard: IEEE 1364-2001 Verilog
// Description:
//   Metastability-hardened SPI Mode 0 Slave Bridge coupling an external STM32
//   microcontroller (CN4 Pmod @ 10 MHz SPI) to the frozen Tiny Tapeout ASIC
//   core (tt_um_scim_core) operating in the internal 50 MHz PL clock domain.
// ============================================================================
// Pedagogical & Silicon Design Notes:
//   1. ASYNC_REG 2-FF / 3-FF CDC Synchronizers:
//      Every external PMOD A input passes through a dedicated multi-stage flip-flop
//      synchronizer chain with (* ASYNC_REG = "TRUE" *) and zero combinational
//      logic between stages. This forces Vivado to co-locate the flip-flops in
//      the same CLB slice, maximizing metastability resolution time (MTBF).
//   2. SPI Mode 0 MISO Advance Timing:
//      At 10 MHz SPI (100 ns bit period) and 50 MHz FPGA clock (20 ns period),
//      the 2-FF synchronizer detects sck_rise ~40-60 ns after external SCK
//      rises. Updating miso_shift on synced sck_rise naturally falls mid-bit,
//      yielding ~40 ns hold margin after the just-sampled rising edge and
//      ~40 ns setup margin before the next rising edge.
//   3. Zero-Wait-State Auto-Readout Caching:
//      Immediately after tt_um_scim_core completes its 256-cycle compute phase,
//      the bridge autonomously reads all 16 signed 13-bit accumulators (32 bytes)
//      into acc_cache while keeping core_busy_o HIGH. When core_busy_o drops
//      LOW, the host STM32 streams all 32 result bytes in a single CMD 0x03
//      SPI burst with zero inter-byte stalls.
// ============================================================================

`default_nettype none

module spi_to_tt_bridge (
    input  wire        clk,             // 50 MHz FPGA master clock
    input  wire        rst_n,           // Active-low PS7 synchronous reset

    // External 3.3V LVCMOS PMOD A SPI Interface (from STM32 CN4)
    input  wire        spi_cs_n_i,      // Pin 1 (Y18): Active-low Chip Select
    input  wire        spi_mosi_i,      // Pin 2 (Y19): Master Out Slave In
    output wire        spi_miso_o,      // Pin 3 (Y16): Master In Slave Out
    input  wire        spi_sck_i,       // Pin 4 (Y17): SPI Clock (Mode 0, <=12.5 MHz)
    output wire        core_busy_o,     // Pin 7 (U18): High during pending/compute/readout
    input  wire        ext_rst_n_i,     // Pin 8 (U19): Active-low external reset from STM32

    // AXI4-Lite Telemetry Outputs (for PYNQ Python Overlay observation)
    output reg  [7:0]  last_cmd_o,
    output wire [7:0]  status_flags_o,
    output reg  [31:0] spi_frame_cnt_o,
    output reg  [31:0] weight_load_cnt_o,
    output reg  [31:0] compute_cnt_o,
    output wire [31:0] last_acc_0_1_o,
    output wire [31:0] last_acc_2_3_o,

    // Hardware Logic Analyzer Snooping (PMOD B) & Board LEDs
    output wire [7:0]  pmod_b_snoop_o,
    output wire [3:0]  led_o
);

    // ========================================================================
    // 1. PROTOCOL COMMAND DEFINITIONS
    // ========================================================================
    localparam [7:0] CMD_LOAD_WEIGHTS    = 8'h01; // 1B cmd + 32B (256 weights MSB->LSB)
    localparam [7:0] CMD_COMPUTE_MODE1   = 8'h02; // 1B cmd + 16B activations (Hybrid ReLU)
    localparam [7:0] CMD_READ_ACCUM      = 8'h03; // 1B cmd + 32B readback (Y0_H,Y0_L..Y15_L)
    localparam [7:0] CMD_PING_WHOAMI     = 8'h04; // 1B cmd + 4B magic (5A C1 16 02)
    localparam [7:0] CMD_COMPUTE_MODE0   = 8'h05; // 1B cmd + 16B activations (Unipolar)

    // ========================================================================
    // 2. METASTABILITY-HARDENED CDC SYNCHRONIZERS (50 MHz Domain)
    // ========================================================================
    (* ASYNC_REG = "TRUE" *) reg [2:0] sck_sync;
    (* ASYNC_REG = "TRUE" *) reg [2:0] cs_sync;
    (* ASYNC_REG = "TRUE" *) reg [1:0] mosi_sync;
    (* ASYNC_REG = "TRUE" *) reg [1:0] ext_rst_sync;

    always @(posedge clk) begin
        if (!rst_n) begin
            sck_sync     <= 3'b000;
            cs_sync      <= 3'b111;
            mosi_sync    <= 2'b00;
            ext_rst_sync <= 2'b11;
        end else begin
            sck_sync     <= {sck_sync[1:0],     spi_sck_i};
            cs_sync      <= {cs_sync[1:0],      spi_cs_n_i};
            mosi_sync    <= {mosi_sync[0],      spi_mosi_i};
            ext_rst_sync <= {ext_rst_sync[0],   ext_rst_n_i};
        end
    end

    wire sck_rise  = (sck_sync[1] == 1'b1) && (sck_sync[2] == 1'b0);
    wire cs_active = (cs_sync[1]  == 1'b0);
    wire cs_fall   = (cs_sync[1]  == 1'b0) && (cs_sync[2] == 1'b1);
    wire mosi_bit  = mosi_sync[1];
    wire core_rst_n = rst_n & ext_rst_sync[1];

    // ========================================================================
    // 3. FROZEN ASIC CORE WIRING (tt_um_scim_core)
    // ========================================================================
    reg  [7:0] core_ui_in;
    reg        core_w_din;
    reg        core_w_shift_en;
    reg        core_wr_act;
    reg        core_ctrl_strobe;

    wire [7:0] core_uo_out;
    wire [7:0] core_uio_out;
    wire [7:0] core_uio_oe;
    wire [7:0] core_uio_in = {core_ctrl_strobe, core_wr_act, core_w_shift_en, core_w_din, 4'b0000};

    wire _unused_bridge = &{1'b0, core_uio_out[7:4], core_uio_oe, 1'b0};

    wire core_busy     = core_uio_out[0];
    wire core_done     = core_uio_out[1];
    wire core_w_dout   = core_uio_out[2];
    wire core_overflow = core_uio_out[3];

    tt_um_scim_core u_scim_core (
        .ui_in   (core_ui_in),
        .uo_out  (core_uo_out),
        .uio_in  (core_uio_in),
        .uio_out (core_uio_out),
        .uio_oe  (core_uio_oe),
        .ena     (1'b1),
        .clk     (clk),
        .rst_n   (core_rst_n)
    );

    // ========================================================================
    // 4. AUTO-READOUT CACHE & CONTROL REGISTERS
    // ========================================================================
    localparam [2:0] RD_IDLE      = 3'd0;
    localparam [2:0] RD_WAIT_BUSY = 3'd1;
    localparam [2:0] RD_WAIT_DONE = 3'd2;
    localparam [2:0] RD_SET_ADDR  = 3'd3;
    localparam [2:0] RD_WAIT_MUX  = 3'd4;
    localparam [2:0] RD_SAMPLE    = 3'd5;

    reg [2:0] rd_state;
    reg [4:0] rd_idx;
    reg       pending_start;
    reg       compute_mode;
    reg [7:0] acc_cache [0:31];

    wire bridge_busy = (rd_state != RD_IDLE) || pending_start || core_busy;
    assign core_busy_o = bridge_busy;

    wire [7:0] status_byte = {
        3'b000,
        ~ext_rst_sync[1],
        core_overflow,
        core_w_dout,
        core_done,
        bridge_busy
    };
    assign status_flags_o = status_byte;

    // Pack first four signed 16-bit accumulators for AXI4-Lite telemetry inspection
    assign last_acc_0_1_o = {acc_cache[2], acc_cache[3], acc_cache[0], acc_cache[1]};
    assign last_acc_2_3_o = {acc_cache[6], acc_cache[7], acc_cache[4], acc_cache[5]};

    // ========================================================================
    // 5. SPI SLAVE SERIALIZER / DESERIALIZER & AUTO-READOUT FSM
    // ========================================================================
    reg [6:0] rx_shift;
    reg [7:0] miso_shift;
    reg [2:0] bit_cnt;
    reg [5:0] byte_cnt;
    reg [7:0] active_cmd;

    assign spi_miso_o = miso_shift[7];

    integer idx_i;
    wire [7:0] completed_byte = {rx_shift, mosi_bit};
    reg  [7:0] next_miso_ping;

    always @(*) begin
        case (byte_cnt)
            6'd1:    next_miso_ping = 8'hC1;
            6'd2:    next_miso_ping = 8'h16;
            6'd3:    next_miso_ping = 8'h02;
            default: next_miso_ping = 8'h00;
        endcase
    end

    always @(posedge clk) begin
        if (!rst_n || !ext_rst_sync[1]) begin
            rx_shift          <= 7'h00;
            miso_shift        <= 8'h00;
            bit_cnt           <= 3'd0;
            byte_cnt          <= 6'd0;
            active_cmd        <= 8'h00;
            last_cmd_o        <= 8'h00;
            spi_frame_cnt_o   <= 32'd0;
            weight_load_cnt_o <= 32'd0;
            compute_cnt_o     <= 32'd0;

            core_ui_in        <= 8'h00;
            core_w_din        <= 1'b0;
            core_w_shift_en   <= 1'b0;
            core_wr_act       <= 1'b0;
            core_ctrl_strobe  <= 1'b0;

            rd_state          <= RD_IDLE;
            rd_idx            <= 5'd0;
            pending_start     <= 1'b0;
            compute_mode      <= 1'b1;

            for (idx_i = 0; idx_i < 32; idx_i = idx_i + 1) begin
                acc_cache[idx_i] <= 8'h00;
            end
        end else begin
            // Guarantee single-cycle pulses to frozen tt_um_scim_core
            core_w_shift_en  <= 1'b0;
            core_wr_act      <= 1'b0;
            core_ctrl_strobe <= 1'b0;

            // ----------------------------------------------------------------
            // A. SPI Mode 0 RX/TX Engine (Driven by CDC-Synced SCK & CS_N)
            // ----------------------------------------------------------------
            if (!cs_active) begin
                bit_cnt    <= 3'd0;
                byte_cnt   <= 6'd0;
                active_cmd <= 8'h00;
                miso_shift <= status_byte;
            end else if (cs_fall) begin
                bit_cnt         <= 3'd0;
                byte_cnt        <= 6'd0;
                active_cmd      <= 8'h00;
                miso_shift      <= status_byte;
                spi_frame_cnt_o <= spi_frame_cnt_o + 32'd1;
            end else if (sck_rise) begin
                rx_shift <= {rx_shift[5:0], mosi_bit};

                // Direct bit-by-bit streaming into weight memory during CMD 0x01 payload
                if ((active_cmd == CMD_LOAD_WEIGHTS) && (byte_cnt >= 6'd1) && (byte_cnt <= 6'd32)) begin
                    core_w_din      <= mosi_bit;
                    core_w_shift_en <= 1'b1;
                end

                if (bit_cnt == 3'd7) begin
                    bit_cnt  <= 3'd0;
                    byte_cnt <= (byte_cnt < 6'd63) ? (byte_cnt + 6'd1) : 6'd63;

                    if (byte_cnt == 6'd0) begin
                        // Byte 0 completed: decode SPI command
                        active_cmd <= completed_byte;
                        last_cmd_o <= completed_byte;

                        if (completed_byte == CMD_LOAD_WEIGHTS) begin
                            weight_load_cnt_o <= weight_load_cnt_o + 32'd1;
                            miso_shift        <= 8'h00;
                        end else if (completed_byte == CMD_COMPUTE_MODE1) begin
                            compute_mode     <= 1'b1;
                            core_ui_in       <= 8'h10; // addr=0, mode=1 (Hybrid ReLU)
                            core_ctrl_strobe <= 1'b1;
                            miso_shift       <= 8'h00;
                        end else if (completed_byte == CMD_COMPUTE_MODE0) begin
                            compute_mode     <= 1'b0;
                            core_ui_in       <= 8'h00; // addr=0, mode=0 (Unipolar)
                            core_ctrl_strobe <= 1'b1;
                            miso_shift       <= 8'h00;
                        end else if (completed_byte == CMD_READ_ACCUM) begin
                            miso_shift <= acc_cache[0];
                        end else if (completed_byte == CMD_PING_WHOAMI) begin
                            miso_shift <= 8'h5A;
                        end else begin
                            miso_shift <= 8'h00;
                        end
                    end else begin
                        // Payload Bytes 1..N completed
                        if ((active_cmd == CMD_COMPUTE_MODE1) || (active_cmd == CMD_COMPUTE_MODE0)) begin
                            if ((byte_cnt >= 6'd1) && (byte_cnt <= 6'd16)) begin
                                core_ui_in  <= completed_byte;
                                core_wr_act <= 1'b1;
                                if (byte_cnt == 6'd16) begin
                                    pending_start <= 1'b1;
                                    compute_cnt_o <= compute_cnt_o + 32'd1;
                                end
                            end
                            miso_shift <= 8'h00;
                        end else if (active_cmd == CMD_READ_ACCUM) begin
                            if (byte_cnt < 6'd32) begin
                                miso_shift <= acc_cache[byte_cnt[4:0]];
                            end else begin
                                miso_shift <= 8'h00;
                            end
                        end else if (active_cmd == CMD_PING_WHOAMI) begin
                            miso_shift <= next_miso_ping;
                        end else begin
                            miso_shift <= 8'h00;
                        end
                    end
                end else begin
                    bit_cnt    <= bit_cnt + 3'd1;
                    miso_shift <= {miso_shift[6:0], 1'b0};
                end
            end

            // ----------------------------------------------------------------
            // B. Deferred Compute Start & Zero-Wait-State Auto-Readout FSM
            // ----------------------------------------------------------------
            if (pending_start) begin
                // Fires 1 cycle after act_regs[15] write strobe so Hole #4 mutex holds cleanly
                pending_start    <= 1'b0;
                core_ui_in       <= {3'b100, compute_mode, 4'b0000}; // start=1, byte_sel=0, mode, addr=0
                core_ctrl_strobe <= 1'b1;
                rd_state         <= RD_WAIT_BUSY;
            end else begin
                case (rd_state)
                    RD_IDLE: begin
                        // Waiting for next compute launch
                    end

                    RD_WAIT_BUSY: begin
                        // Wait until tt_um_scim_core enters FSM_CLEAR/FSM_COMPUTE (busy=1)
                        if (core_busy) begin
                            rd_state <= RD_WAIT_DONE;
                        end
                    end

                    RD_WAIT_DONE: begin
                        // Wait until all 256 LFSR/Wallace cycles finish (busy=0, done=1)
                        if (!core_busy && core_done) begin
                            rd_idx   <= 5'd0;
                            rd_state <= RD_SET_ADDR;
                        end
                    end

                    RD_SET_ADDR: begin
                        // Select column rd_idx[4:1] and byte_sel = ~rd_idx[0] (even=HIGH, odd=LOW)
                        core_ui_in       <= {1'b0, ~rd_idx[0], 1'b0, compute_mode, rd_idx[4:1]};
                        core_ctrl_strobe <= 1'b1;
                        rd_state         <= RD_WAIT_MUX;
                    end

                    RD_WAIT_MUX: begin
                        // Wait 1 full 50 MHz clock after tt_um_scim_core captures addr & byte_sel
                        rd_state <= RD_SAMPLE;
                    end

                    RD_SAMPLE: begin
                        acc_cache[rd_idx] <= core_uo_out;
                        if (rd_idx == 5'd31) begin
                            rd_state <= RD_IDLE;
                        end else begin
                            rd_idx   <= rd_idx + 5'd1;
                            rd_state <= RD_SET_ADDR;
                        end
                    end

                    default: begin
                        rd_state <= RD_IDLE;
                    end
                endcase
            end
        end
    end

    // ========================================================================
    // 6. PYNQ-Z2 VISIBLE STATUS LEDs & PMOD B LOGIC ANALYZER SNOOPING
    // ========================================================================
    reg [24:0] heartbeat_cnt;
    reg [21:0] spi_led_timer;     // ~84 ms pulse stretcher @ 50 MHz
    reg [21:0] compute_led_timer; // ~84 ms pulse stretcher @ 50 MHz

    always @(posedge clk) begin
        if (!rst_n) begin
            heartbeat_cnt     <= 25'd0;
            spi_led_timer     <= 22'd0;
            compute_led_timer <= 22'd0;
        end else begin
            heartbeat_cnt <= heartbeat_cnt + 25'd1;

            if (cs_fall) begin
                spi_led_timer <= 22'h3F_FFFF;
            end else if (spi_led_timer != 22'd0) begin
                spi_led_timer <= spi_led_timer - 22'd1;
            end

            if (pending_start) begin
                compute_led_timer <= 22'h3F_FFFF;
            end else if (compute_led_timer != 22'd0) begin
                compute_led_timer <= compute_led_timer - 22'd1;
            end
        end
    end

    assign led_o[0] = heartbeat_cnt[24];          // ~1.5 Hz PL clock alive heartbeat
    assign led_o[1] = (spi_led_timer != 22'd0);   // Blinks on incoming SPI traffic
    assign led_o[2] = (compute_led_timer != 22'd0); // Blinks on SCIM hardware compute
    assign led_o[3] = core_overflow | (~ext_rst_sync[1]); // Overflow or external reset

    // PMOD B (JB1..JB4) Breakout for DSLogic Plus / Waveforms
    assign pmod_b_snoop_o[0] = sck_sync[1];       // JB1_P (W14)
    assign pmod_b_snoop_o[1] = cs_active;         // JB1_N (Y14)
    assign pmod_b_snoop_o[2] = bridge_busy;       // JB2_P (T11)
    assign pmod_b_snoop_o[3] = core_done;         // JB2_N (T10)
    assign pmod_b_snoop_o[4] = core_w_shift_en;   // JB3_P (V16)
    assign pmod_b_snoop_o[5] = core_wr_act;       // JB3_N (W16)
    assign pmod_b_snoop_o[6] = core_ctrl_strobe;  // JB4_P (V12)
    assign pmod_b_snoop_o[7] = core_overflow;     // JB4_N (W13)

endmodule

`default_nettype wire
