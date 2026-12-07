/**
 * @file scim_coprocessor.c
 * @brief STM32 B-U585I-IOT02A Hardware SPI Driver & Inference Engine for CIMTinyTO.
 */

#include "scim_coprocessor.h"
#include <string.h>

#ifdef STM32U585xx
#include "scim_hw_spi1.h"
#endif

/* Active execution backend (defaults to CPU sim until FPGA detected) */
static ScimBackend_t s_backend = SCIM_BACKEND_CPU_SIM;

/* Internal shadow registers modeling the 256 standard-cell DFFs on CIMTinyTO */
static int8_t s_current_weights[SCIM_ROWS][SCIM_COLS];
static bool s_weights_loaded = false;

void scim_set_backend(ScimBackend_t backend) {
    s_backend = backend;
}

ScimBackend_t scim_get_backend(void) {
    return s_backend;
}

int scim_fpga_ping(uint8_t id_out[4], uint8_t *status_out) {
#ifdef STM32U585xx
    uint8_t tx[5] = { 0x04, 0x00, 0x00, 0x00, 0x00 };
    uint8_t rx[5] = { 0 };
    if (scim_hw_spi1_transfer(tx, rx, 5) != 0) {
        return -1;
    }
    if (status_out) {
        *status_out = rx[0];
    }
    if (id_out) {
        id_out[0] = rx[1];
        id_out[1] = rx[2];
        id_out[2] = rx[3];
        id_out[3] = rx[4];
    }
    if (rx[1] == 0x5AU && rx[2] == 0xC1U && rx[3] == 0x16U && rx[4] == 0x02U) {
        return 0;
    }
    return -2;
#else
    if (status_out) {
        *status_out = 0;
    }
    if (id_out) {
        memset(id_out, 0, 4);
    }
    return -1;
#endif
}

int scim_fpga_load_weights_raw(const uint8_t packed_32[32]) {
#ifdef STM32U585xx
    if (packed_32 == NULL) {
        return -1;
    }
    uint8_t tx[33];
    tx[0] = 0x01U; /* CMD_LOAD_WEIGHTS */
    memcpy(&tx[1], packed_32, 32);
    return scim_hw_spi1_transfer(tx, NULL, 33);
#else
    (void)packed_32;
    return -1;
#endif
}

int scim_fpga_compute_raw(uint8_t mode_cmd, const uint8_t act_16[SCIM_ROWS], int16_t y_out[SCIM_COLS], uint32_t *latency_us_out) {
#ifdef STM32U585xx
    if (act_16 == NULL || y_out == NULL) {
        return -1;
    }

    uint8_t tx_act[17];
    tx_act[0] = mode_cmd; /* 0x02 = Mode 1 (Hybrid ReLU), 0x05 = Mode 0 (Unipolar) */
    memcpy(&tx_act[1], act_16, SCIM_ROWS);

    uint32_t t0 = DWT->CYCCNT;

    if (scim_hw_spi1_transfer(tx_act, NULL, 17) != 0) {
        return -1;
    }

    /* Allow ~2 us (320 CPU cycles @ 160 MHz) for 2-FF CDC + pending_start to assert BUSY */
    uint32_t t_settle = DWT->CYCCNT;
    while ((DWT->CYCCNT - t_settle) < 320U) {
        __NOP();
    }

    /* Wait for hardware 256-cycle compute + 32-byte auto-readout cache (~7.1 us typical, 2 ms timeout) */
    uint32_t t_wait = DWT->CYCCNT;
    while (scim_hw_spi1_is_busy()) {
        if ((DWT->CYCCNT - t_wait) > 320000U) {
            return -2;
        }
    }

    /* Stream all 32 cached result bytes back via CMD 0x03 (zero wait states) */
    uint8_t tx_rd[33];
    uint8_t rx_rd[33];
    memset(tx_rd, 0, sizeof(tx_rd));
    memset(rx_rd, 0, sizeof(rx_rd));
    tx_rd[0] = 0x03U; /* CMD_READ_ACCUM */

    if (scim_hw_spi1_transfer(tx_rd, rx_rd, 33) != 0) {
        return -3;
    }

    for (int k = 0; k < SCIM_COLS; k++) {
        y_out[k] = (int16_t)(((uint16_t)rx_rd[1 + 2 * k] << 8) | (uint16_t)rx_rd[2 + 2 * k]);
    }

    if (latency_us_out != NULL) {
        *latency_us_out = (DWT->CYCCNT - t0) / 160U;
    }
    return 0;
#else
    (void)mode_cmd;
    (void)act_16;
    (void)y_out;
    if (latency_us_out != NULL) {
        *latency_us_out = 0;
    }
    return -1;
#endif
}

void scim_coprocessor_init(void) {
    scim_coprocessor_reset();
}

void scim_coprocessor_reset(void) {
    memset(s_current_weights, 0, sizeof(s_current_weights));
    s_weights_loaded = false;
#ifdef STM32U585xx
    if (s_backend == SCIM_BACKEND_FPGA_SPI) {
        scim_hw_spi1_reset_pulse(2);
    }
#endif
}

void scim_load_weights(const int8_t weights[SCIM_ROWS][SCIM_COLS]) {
    /*
     * Stationary Weight Shift:
     * Shifts 256 bits of bipolar weights {-1, +1} into on-chip DFFs.
     * In C, weights[col][row] indexes [output_col][input_row].
     * In tt_um_scim_core.v, w_cell = weight_matrix[row*16 + col], shifted MSB-first.
     */
    for (int r = 0; r < SCIM_ROWS; r++) {
        for (int c = 0; c < SCIM_COLS; c++) {
            s_current_weights[r][c] = (weights[r][c] >= 0) ? 1 : -1;
        }
    }
    s_weights_loaded = true;

#ifdef STM32U585xx
    if (s_backend == SCIM_BACKEND_FPGA_SPI) {
        uint8_t packed[32];
        memset(packed, 0, sizeof(packed));
        for (int step = 0; step < 256; step++) {
            int hw_idx = 255 - step;
            int row = hw_idx >> 4;
            int col = hw_idx & 0x0F;
            if (weights[col][row] >= 0) {
                packed[step >> 3] |= (uint8_t)(1U << (7 - (step & 7)));
            }
        }
        scim_fpga_load_weights_raw(packed);
    }
#endif
}

void scim_compute_tile(const uint8_t act_16[SCIM_ROWS], int16_t y_out[SCIM_COLS]) {
    /*
     * Mode 1 (Hybrid ReLU):
     * Delta_j = 2 * sum(w_ij & a_i) - sum(a_i) = sum_i(W_{j,i} * A_i)
     * Signed 13-bit output in [-4096, +4095].
     */
#ifdef STM32U585xx
    if (s_backend == SCIM_BACKEND_FPGA_SPI) {
        if (scim_fpga_compute_raw(0x02U, act_16, y_out, NULL) == 0) {
            return;
        }
    }
#endif
    for (int col = 0; col < SCIM_COLS; col++) {
        int32_t sum = 0;
        for (int row = 0; row < SCIM_ROWS; row++) {
            sum += (int32_t)s_current_weights[col][row] * (int32_t)act_16[row];
        }
        y_out[col] = (int16_t)sum;
    }
}

void scim_execute_stationary_layer(
    const uint8_t spec_in[SCIM_ROWS][SCIM_NUM_FRAMES],
    const int32_t mult_16[SCIM_COLS],
    const int32_t bias_16[SCIM_COLS],
    int shift,
    uint8_t feat_out[SCIM_COLS][SCIM_NUM_FRAMES]
) {
    /*
     * Stationary Weight Execution:
     * Weights remain static in DFFs while all 32 temporal frames stream sequentially.
     * Weight toggling factor alpha = 0 -> 0 W dynamic power for weight registers!
     */
    for (int t = 0; t < SCIM_NUM_FRAMES; t++) {
        uint8_t act_vec[SCIM_ROWS];
        for (int r = 0; r < SCIM_ROWS; r++) {
            act_vec[r] = spec_in[r][t];
        }

        int16_t y_raw[SCIM_COLS];
        scim_compute_tile(act_vec, y_raw);

        /* Requantization: ((Y_raw * M_c + B_c) >> shift) clamped to [0, 255] */
        for (int c = 0; c < SCIM_COLS; c++) {
            int64_t scaled = ((int64_t)y_raw[c] * (int64_t)mult_16[c]) + (int64_t)bias_16[c];
            int32_t val = (int32_t)(scaled >> shift);
            if (val < 0) val = 0;
            if (val > 255) val = 255;
            feat_out[c][t] = (uint8_t)val;
        }
    }
}

void scim_depthwise_smoothing_3tap(
    const uint8_t in_feat[SCIM_ROWS][SCIM_NUM_FRAMES],
    uint8_t out_feat[SCIM_ROWS][SCIM_NUM_FRAMES]
) {
    /*
     * 3-tap temporal box filter: (left + 2*center + right + 2) >> 2
     * Smooths frame-to-frame stochastic variance with zero floating-point ops.
     */
    for (int c = 0; c < SCIM_ROWS; c++) {
        for (int t = 0; t < SCIM_NUM_FRAMES; t++) {
            int32_t left   = (t > 0) ? in_feat[c][t - 1] : in_feat[c][0];
            int32_t center = in_feat[c][t];
            int32_t right  = (t < SCIM_NUM_FRAMES - 1) ? in_feat[c][t + 1] : in_feat[c][SCIM_NUM_FRAMES - 1];

            int32_t val = (left + 2 * center + right + 2) >> 2;
            if (val < 0) val = 0;
            if (val > 255) val = 255;
            out_feat[c][t] = (uint8_t)val;
        }
    }
}

void scim_global_average_pool(
    const uint8_t in_feat[SCIM_ROWS][SCIM_NUM_FRAMES],
    uint8_t gap_out_16[SCIM_ROWS]
) {
    /*
     * Integer Global Average Pooling:
     * sum(x_i) + 16 (for rounding) >> 5 (division by 32).
     */
    for (int c = 0; c < SCIM_ROWS; c++) {
        int32_t sum = 0;
        for (int t = 0; t < SCIM_NUM_FRAMES; t++) {
            sum += in_feat[c][t];
        }
        int32_t avg = (sum + (SCIM_NUM_FRAMES >> 1)) / SCIM_NUM_FRAMES;
        if (avg < 0) avg = 0;
        if (avg > 255) avg = 255;
        gap_out_16[c] = (uint8_t)avg;
    }
}

void scim_adaptive_average_pool(
    const uint8_t in_feat[SCIM_ROWS][SCIM_NUM_FRAMES],
    const uint8_t spec_in[SCIM_ROWS][SCIM_NUM_FRAMES],
    uint8_t gap_out_16[SCIM_ROWS]
) {
    /*
     * Adaptive Active-Frame Energy-Normalized Pooling:
     * 1. Detect which temporal frames contain active acoustic speech energy
     *    by computing the column energy sum across 16 Mel filterbank channels.
     * 2. Average ONLY across active frames to prevent trailing silence from
     *    diluting the 8-bit dynamic range of fast (150-250 ms) utterances.
     */
    uint8_t active_mask[SCIM_NUM_FRAMES];
    int num_active = 0;

    for (int t = 0; t < SCIM_NUM_FRAMES; t++) {
        uint32_t col_energy = 0;
        for (int r = 0; r < SCIM_ROWS; r++) {
            col_energy += spec_in[r][t];
        }
        /* Active frame threshold: column energy > 120 counts */
        if (col_energy > 120) {
            active_mask[t] = 1;
            num_active++;
        } else {
            active_mask[t] = 0;
        }
    }

    /* Fallback: if entire window is silence, pool across all 32 frames */
    if (num_active == 0) {
        for (int t = 0; t < SCIM_NUM_FRAMES; t++) {
            active_mask[t] = 1;
        }
        num_active = SCIM_NUM_FRAMES;
    }

    /* 3. Compute energy-normalized average over active frames */
    for (int c = 0; c < SCIM_ROWS; c++) {
        uint32_t sum = 0;
        for (int t = 0; t < SCIM_NUM_FRAMES; t++) {
            if (active_mask[t]) {
                sum += in_feat[c][t];
            }
        }
        /* Integer division with half-up rounding */
        uint32_t avg = (sum + (uint32_t)(num_active >> 1)) / (uint32_t)num_active;
        if (avg > 255) avg = 255;
        gap_out_16[c] = (uint8_t)avg;
    }
}

void scim_classify_head(
    const uint8_t gap_16[SCIM_ROWS],
    const int8_t class_weights[SCIM_COLS][SCIM_ROWS],
    const int32_t class_biases[SCIM_COLS],
    int num_classes,
    int32_t logits_out[SCIM_COLS]
) {
    /*
     * Dense Linear Classifier:
     * Logits_k = sum_i(W_{k,i} * GAP_i) + Bias_k
     */
#ifdef STM32U585xx
    if (s_backend == SCIM_BACKEND_FPGA_SPI) {
        int16_t y_raw[SCIM_COLS];
        scim_load_weights(class_weights);
        scim_compute_tile(gap_16, y_raw);
        for (int k = 0; k < num_classes; k++) {
            logits_out[k] = (int32_t)y_raw[k] + class_biases[k];
        }
        return;
    }
#endif
    for (int k = 0; k < num_classes; k++) {
        int32_t dot = 0;
        for (int i = 0; i < SCIM_ROWS; i++) {
            dot += (int32_t)class_weights[k][i] * (int32_t)gap_16[i];
        }
        logits_out[k] = dot + class_biases[k];
    }
}
