// ============================================================================
// Module: tt_scim_stage2_wrapper
// Project: CIMTinyTO (PYNQ-Z2 Stage 2 Multi-Board Co-Emulation)
// Standard: IEEE 1364-2001 Verilog
// Description:
//   32-bit AXI4-Lite slave telemetry wrapper for spi_to_tt_bridge and frozen
//   tt_um_scim_core, exposing PMOD A SPI pins, PMOD B snooping pins, and
//   board LEDs to the PYNQ-Z2 Vivado Block Design.
// ============================================================================

`default_nettype none

module tt_scim_stage2_wrapper #(
    parameter integer C_S_AXI_DATA_WIDTH = 32,
    parameter integer C_S_AXI_ADDR_WIDTH = 6
)(
    // AXI4-Lite Clock & Reset (50 MHz PS7 FCLK_CLK0)
    input  wire                                  s_axi_aclk,
    input  wire                                  s_axi_aresetn,

    // AXI4-Lite Write Address Channel
    input  wire [C_S_AXI_ADDR_WIDTH-1:0]         s_axi_awaddr,
    input  wire [2:0]                            s_axi_awprot,
    input  wire                                  s_axi_awvalid,
    output reg                                   s_axi_awready,

    // AXI4-Lite Write Data Channel
    input  wire [C_S_AXI_DATA_WIDTH-1:0]         s_axi_wdata,
    input  wire [(C_S_AXI_DATA_WIDTH/8)-1:0]     s_axi_wstrb,
    input  wire                                  s_axi_wvalid,
    output reg                                   s_axi_wready,

    // AXI4-Lite Write Response Channel
    output reg  [1:0]                            s_axi_bresp,
    output reg                                   s_axi_bvalid,
    input  wire                                  s_axi_bready,

    // AXI4-Lite Read Address Channel
    input  wire [C_S_AXI_ADDR_WIDTH-1:0]         s_axi_araddr,
    input  wire [2:0]                            s_axi_arprot,
    input  wire                                  s_axi_arvalid,
    output reg                                   s_axi_arready,

    // AXI4-Lite Read Data Channel
    output reg  [C_S_AXI_DATA_WIDTH-1:0]         s_axi_rdata,
    output reg  [1:0]                            s_axi_rresp,
    output reg                                   s_axi_rvalid,
    input  wire                                  s_axi_rready,

    // External PMOD A Interface (STM32 CN4 <-> PYNQ-Z2 PMOD A)
    input  wire                                  spi_cs_n,
    input  wire                                  spi_mosi,
    output wire                                  spi_miso,
    input  wire                                  spi_sck,
    output wire                                  core_busy,
    input  wire                                  ext_rst_n,

    // External PMOD B Snooping & PYNQ-Z2 User LEDs
    output wire [7:0]                            pmod_b,
    output wire [3:0]                            led
);

    // Read-only telemetry register offsets
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_MAGIC           = 6'h00; // 0x53433202 ("SC2\x02")
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_STATUS          = 6'h04; // {16'd0, status_flags, last_cmd}
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_WEIGHT_LOAD_CNT = 6'h08;
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_COMPUTE_CNT     = 6'h0C;
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_SPI_FRAME_CNT   = 6'h10;
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_LAST_ACC_0_1    = 6'h14;
    localparam [C_S_AXI_ADDR_WIDTH-1:0] ADDR_REG_LAST_ACC_2_3    = 6'h18;

    wire _unused_axi = &{1'b0, s_axi_awaddr, s_axi_awprot, s_axi_wdata, s_axi_wstrb, s_axi_arprot, 1'b0};

    wire [7:0]  w_last_cmd;
    wire [7:0]  w_status_flags;
    wire [31:0] w_spi_frame_cnt;
    wire [31:0] w_weight_load_cnt;
    wire [31:0] w_compute_cnt;
    wire [31:0] w_last_acc_0_1;
    wire [31:0] w_last_acc_2_3;

    spi_to_tt_bridge u_bridge (
        .clk               (s_axi_aclk),
        .rst_n             (s_axi_aresetn),
        .spi_cs_n_i        (spi_cs_n),
        .spi_mosi_i        (spi_mosi),
        .spi_miso_o        (spi_miso),
        .spi_sck_i         (spi_sck),
        .core_busy_o       (core_busy),
        .ext_rst_n_i       (ext_rst_n),
        .last_cmd_o        (w_last_cmd),
        .status_flags_o    (w_status_flags),
        .spi_frame_cnt_o   (w_spi_frame_cnt),
        .weight_load_cnt_o (w_weight_load_cnt),
        .compute_cnt_o     (w_compute_cnt),
        .last_acc_0_1_o    (w_last_acc_0_1),
        .last_acc_2_3_o    (w_last_acc_2_3),
        .pmod_b_snoop_o    (pmod_b),
        .led_o             (led)
    );

    // ========================================================================
    // AXI4-LITE WRITE CHANNEL (No-Op OKAY Acknowledgement)
    // ========================================================================
    always @(posedge s_axi_aclk) begin
        if (!s_axi_aresetn) begin
            s_axi_awready <= 1'b0;
            s_axi_wready  <= 1'b0;
            s_axi_bvalid  <= 1'b0;
            s_axi_bresp   <= 2'b00;
        end else begin
            if (!s_axi_bvalid && s_axi_awvalid && s_axi_wvalid && !s_axi_awready) begin
                s_axi_awready <= 1'b1;
                s_axi_wready  <= 1'b1;
                s_axi_bvalid  <= 1'b1;
                s_axi_bresp   <= 2'b00;
            end else begin
                s_axi_awready <= 1'b0;
                s_axi_wready  <= 1'b0;
            end

            if (s_axi_bvalid && s_axi_bready) begin
                s_axi_bvalid <= 1'b0;
            end
        end
    end

    // ========================================================================
    // AXI4-LITE READ CHANNEL (Single-Cycle Telemetry Readout)
    // ========================================================================
    always @(posedge s_axi_aclk) begin
        if (!s_axi_aresetn) begin
            s_axi_arready <= 1'b0;
            s_axi_rvalid  <= 1'b0;
            s_axi_rresp   <= 2'b00;
            s_axi_rdata   <= {C_S_AXI_DATA_WIDTH{1'b0}};
        end else begin
            if (!s_axi_rvalid && s_axi_arvalid && !s_axi_arready) begin
                s_axi_arready <= 1'b1;
                s_axi_rvalid  <= 1'b1;
                s_axi_rresp   <= 2'b00;

                case (s_axi_araddr[C_S_AXI_ADDR_WIDTH-1:0])
                    ADDR_REG_MAGIC:           s_axi_rdata <= 32'h5343_3202;
                    ADDR_REG_STATUS:          s_axi_rdata <= {16'h0000, w_status_flags, w_last_cmd};
                    ADDR_REG_WEIGHT_LOAD_CNT: s_axi_rdata <= w_weight_load_cnt;
                    ADDR_REG_COMPUTE_CNT:     s_axi_rdata <= w_compute_cnt;
                    ADDR_REG_SPI_FRAME_CNT:   s_axi_rdata <= w_spi_frame_cnt;
                    ADDR_REG_LAST_ACC_0_1:    s_axi_rdata <= w_last_acc_0_1;
                    ADDR_REG_LAST_ACC_2_3:    s_axi_rdata <= w_last_acc_2_3;
                    default:                  s_axi_rdata <= 32'hDEADBEEF;
                endcase
            end else begin
                s_axi_arready <= 1'b0;
            end

            if (s_axi_rvalid && s_axi_rready) begin
                s_axi_rvalid <= 1'b0;
            end
        end
    end

endmodule

`default_nettype wire
