/**
 * @file scim_hw_spi1.c
 * @brief STM32 B-U585I-IOT02A CN4 Pmod Hardware SPI1 Driver & Gate-4 Self-Test.
 *
 * Pedagogical Silicon Design Highlights:
 * 1. Independent Power Domains (VDDIO2): On STM32U585, GPIOG[15:2] are electrically
 *    isolated after reset. Because SystemClock_Config() turns PWR clock back off, we
 *    explicitly re-enable PWR clock and call HAL_PWREx_EnableVddIO2() so PG7 (RST_N)
 *    can actively drive 3.3V CMOS output levels instead of staying High-Z.
 * 2. Board Switch Routing (PH13): On the B-U585I Discovery PCB, an analog switch
 *    multiplexes CN4 between UART2 and SPI1. Driving PH13 LOW locks CN4 to SPI1.
 * 3. Signal Integrity & Crowbar Protection:
 *    - MEDIUM GPIO slew rate damps jumper-wire ringing/overshoot while cleanly passing 10 MHz.
 *    - PULLDOWN on MISO (PE14) and BUSY (PE4) prevents floating CMOS inputs from drifting
 *      to VDD/2 (~1.65V) and triggering shoot-through crowbar current when unplugged.
 *    - MasterKeepIOState=ENABLE keeps SCK/MOSI cleanly driven between SPI transactions.
 * 4. CDC Oversampling Margin: SPI1 Prescaler /32 gives 160 MHz / 32 = 5.0 MHz (200 ns bit period),
 *    yielding a 10x oversampling margin into the PYNQ-Z2 50 MHz 2-FF CDC synchronizer and >100 ns MISO
 *    setup margin across the PYNQ-Z2 200-ohm PMOD series resistors and jumper cables.
 */

#include "scim_hw_spi1.h"
#include <stdio.h>
#include <string.h>

static SPI_HandleTypeDef s_hspi1;
static int s_spi1_ready = 0;

int scim_hw_spi1_init(void)
{
    GPIO_InitTypeDef gpio_init = {0};
    RCC_PeriphCLKInitTypeDef periph_clk_init = {0};
    SPI_AutonomousModeConfTypeDef auto_mode_cfg = {0};

    /* 1. Re-enable PWR peripheral clock & unlock VDDIO2 domain for GPIOG (PG7 RST_N) */
    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWREx_EnableVddIO2();

    /* 2. Enable GPIO port clocks for PA4, PE4/13/14/15, PG7, PH13 */
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();
    __HAL_RCC_GPIOH_CLK_ENABLE();

    /* 3. Route on-board B-U585I analog mux PH13 LOW -> selects SPI1 on CN4 Pmod (UM2839 Table 27) */
    HAL_GPIO_WritePin(SCIM_MUX_PORT, SCIM_MUX_PIN, GPIO_PIN_RESET);
    gpio_init.Pin = SCIM_MUX_PIN;
    gpio_init.Mode = GPIO_MODE_OUTPUT_PP;
    gpio_init.Pull = GPIO_NOPULL;
    gpio_init.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(SCIM_MUX_PORT, &gpio_init);
    HAL_GPIO_WritePin(SCIM_MUX_PORT, SCIM_MUX_PIN, GPIO_PIN_RESET);

    /* 4. Configure PA4 (CN4 Pin 1: CS_N) as active-low push-pull output, idle HIGH */
    HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_SET);
    gpio_init.Pin = SCIM_CS_PIN;
    gpio_init.Mode = GPIO_MODE_OUTPUT_PP;
    gpio_init.Pull = GPIO_NOPULL;
    gpio_init.Speed = GPIO_SPEED_FREQ_MEDIUM;
    HAL_GPIO_Init(SCIM_CS_PORT, &gpio_init);
    HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_SET);

    /* 5. Configure PG7 (CN4 Pin 8: RST_N) as active-low push-pull output, idle HIGH */
    HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_SET);
    gpio_init.Pin = SCIM_RST_PIN;
    gpio_init.Mode = GPIO_MODE_OUTPUT_PP;
    gpio_init.Pull = GPIO_NOPULL;
    gpio_init.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(SCIM_RST_PORT, &gpio_init);
    HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_SET);

    /* 6. Configure PE4 (CN4 Pin 7: BUSY) as input with pull-down (no floating CMOS crowbar current) */
    gpio_init.Pin = SCIM_BUSY_PIN;
    gpio_init.Mode = GPIO_MODE_INPUT;
    gpio_init.Pull = GPIO_PULLDOWN;
    gpio_init.Speed = GPIO_SPEED_FREQ_MEDIUM;
    HAL_GPIO_Init(SCIM_BUSY_PORT, &gpio_init);

    /* 7. Route SYSCLK (160 MHz) as SPI1 kernel clock */
    periph_clk_init.PeriphClockSelection = RCC_PERIPHCLK_SPI1;
    periph_clk_init.Spi1ClockSelection = RCC_SPI1CLKSOURCE_SYSCLK;
    if (HAL_RCCEx_PeriphCLKConfig(&periph_clk_init) != HAL_OK) {
        return -1;
    }

    /* 8. Enable SPI1 peripheral clock */
    __HAL_RCC_SPI1_CLK_ENABLE();

    /* 9. Configure PE13 (SCK) & PE15 (MOSI) -> AF5 SPI1, MEDIUM speed damps wire ringing */
    gpio_init.Pin = SCIM_SCK_PIN | SCIM_MOSI_PIN;
    gpio_init.Mode = GPIO_MODE_AF_PP;
    gpio_init.Pull = GPIO_NOPULL;
    gpio_init.Speed = GPIO_SPEED_FREQ_MEDIUM;
    gpio_init.Alternate = GPIO_AF5_SPI1;
    HAL_GPIO_Init(SCIM_SPI_PORT, &gpio_init);

    /* 10. Configure PE14 (MISO) -> AF5 SPI1 with PULLDOWN (reads clean 0x00 if jumper absent) */
    gpio_init.Pin = SCIM_MISO_PIN;
    gpio_init.Mode = GPIO_MODE_AF_PP;
    gpio_init.Pull = GPIO_PULLDOWN;
    gpio_init.Speed = GPIO_SPEED_FREQ_MEDIUM;
    gpio_init.Alternate = GPIO_AF5_SPI1;
    HAL_GPIO_Init(SCIM_SPI_PORT, &gpio_init);

    /* 11. Initialize SPI1 Master in Mode 0 (CPOL=0, CPHA=0) @ 5.0 MHz (160 MHz / 32) */
    memset(&s_hspi1, 0, sizeof(s_hspi1));
    s_hspi1.Instance = SPI1;
    s_hspi1.Init.Mode = SPI_MODE_MASTER;
    s_hspi1.Init.Direction = SPI_DIRECTION_2LINES;
    s_hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
    s_hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
    s_hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
    s_hspi1.Init.NSS = SPI_NSS_SOFT;
    s_hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_32;
    s_hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
    s_hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
    s_hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    s_hspi1.Init.CRCPolynomial = 0x7;
    s_hspi1.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    s_hspi1.Init.NSSPolarity = SPI_NSS_POLARITY_LOW;
    s_hspi1.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
    s_hspi1.Init.MasterSSIdleness = SPI_MASTER_SS_IDLENESS_00CYCLE;
    s_hspi1.Init.MasterInterDataIdleness = SPI_MASTER_INTERDATA_IDLENESS_00CYCLE;
    s_hspi1.Init.MasterReceiverAutoSusp = SPI_MASTER_RX_AUTOSUSP_DISABLE;
    s_hspi1.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_ENABLE;
    s_hspi1.Init.IOSwap = SPI_IO_SWAP_DISABLE;
    s_hspi1.Init.ReadyMasterManagement = SPI_RDY_MASTER_MANAGEMENT_INTERNALLY;
    s_hspi1.Init.ReadyPolarity = SPI_RDY_POLARITY_HIGH;

    if (HAL_SPI_Init(&s_hspi1) != HAL_OK) {
        return -2;
    }

    auto_mode_cfg.TriggerState = SPI_AUTO_MODE_DISABLE;
    auto_mode_cfg.TriggerSelection = SPI_GRP1_GPDMA_CH0_TCF_TRG;
    auto_mode_cfg.TriggerPolarity = SPI_TRIG_POLARITY_RISING;
    if (HAL_SPIEx_SetConfigAutonomousMode(&s_hspi1, &auto_mode_cfg) != HAL_OK) {
        return -3;
    }

    s_spi1_ready = 1;
    return 0;
}

int scim_hw_spi1_transfer(const uint8_t *tx_buf, uint8_t *rx_buf, uint16_t len)
{
    uint8_t scratch_rx[256];
    uint8_t *rx_ptr = rx_buf;

    if (!s_spi1_ready || tx_buf == NULL || len == 0) {
        return -1;
    }

    if (rx_ptr == NULL) {
        if (len > sizeof(scratch_rx)) {
            return -2;
        }
        rx_ptr = scratch_rx;
    }

    HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_RESET);
    HAL_StatusTypeDef status = HAL_SPI_TransmitReceive(&s_hspi1, (uint8_t *)tx_buf, rx_ptr, len, 100);
    HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_SET);

    return (status == HAL_OK) ? 0 : -3;
}

void scim_hw_spi1_reset_pulse(uint32_t pulse_ms)
{
    HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_RESET);
    HAL_Delay(pulse_ms);
    HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_SET);
}

int scim_hw_spi1_is_busy(void)
{
    return (HAL_GPIO_ReadPin(SCIM_BUSY_PORT, SCIM_BUSY_PIN) == GPIO_PIN_SET) ? 1 : 0;
}

int scim_hw_spi1_run_loopback_selftest(void)
{
    int total_errors = 0;
    int all_zero_rx = 1;

    printf("\r\n===================================================================\r\n");
    printf(" [CN4 SPI1 GATE-4 SELF-TEST] 1-Wire Loopback (Pin 2 MOSI <-> Pin 3 MISO)\r\n");
    printf(" [PIN STATE] PH13=%d (0=SPI1) | PA4=%d (CS_N) | PG7=%d (RST_N) | PE4=%d (BUSY)\r\n",
           (int)HAL_GPIO_ReadPin(SCIM_MUX_PORT, SCIM_MUX_PIN),
           (int)HAL_GPIO_ReadPin(SCIM_CS_PORT, SCIM_CS_PIN),
           (int)HAL_GPIO_ReadPin(SCIM_RST_PORT, SCIM_RST_PIN),
           (int)HAL_GPIO_ReadPin(SCIM_BUSY_PORT, SCIM_BUSY_PIN));

    if (!s_spi1_ready) {
        printf(" [ERROR] SPI1 hardware driver not initialized!\r\n");
        printf(" [SELFTEST_FAIL] Total mismatches: -1\r\n");
        return -1;
    }

    /* Test 1: 8-byte bit-pattern integrity */
    const uint8_t pat_tx[8] = {0xA5, 0x5A, 0xFF, 0x00, 0xAA, 0x55, 0x01, 0x80};
    uint8_t pat_rx[8] = {0};
    int err1 = 0;

    if (scim_hw_spi1_transfer(pat_tx, pat_rx, 8) != 0) {
        printf(" [Test 1] HAL_SPI_TransmitReceive failed!\r\n");
        total_errors += 8;
    } else {
        for (int i = 0; i < 8; i++) {
            if (pat_rx[i] != 0x00) {
                all_zero_rx = 0;
            }
            if (pat_tx[i] != pat_rx[i]) {
                err1++;
            }
        }
        total_errors += err1;
        printf(" [Test 1] Bit Pattern (8B)     : %d/8 matched | RX: %02X %02X %02X %02X %02X %02X %02X %02X\r\n",
               8 - err1,
               pat_rx[0], pat_rx[1], pat_rx[2], pat_rx[3],
               pat_rx[4], pat_rx[5], pat_rx[6], pat_rx[7]);
    }

    /* Test 2: Full 256-byte ramp burst + DWT timing */
    uint8_t ramp_tx[256];
    uint8_t ramp_rx[256];
    int err2 = 0;
    for (int i = 0; i < 256; i++) {
        ramp_tx[i] = (uint8_t)i;
        ramp_rx[i] = 0;
    }

    uint32_t t0 = DWT->CYCCNT;
    int rc2 = scim_hw_spi1_transfer(ramp_tx, ramp_rx, 256);
    uint32_t cycles2 = DWT->CYCCNT - t0;
    uint32_t us2 = cycles2 / 160U; /* 160 MHz SYSCLK */

    if (rc2 != 0) {
        printf(" [Test 2] HAL_SPI_TransmitReceive failed!\r\n");
        total_errors += 256;
    } else {
        for (int i = 0; i < 256; i++) {
            if (ramp_rx[i] != 0x00) {
                all_zero_rx = 0;
            }
            if (ramp_tx[i] != ramp_rx[i]) {
                err2++;
            }
        }
        total_errors += err2;
        uint32_t mbps_x100 = (us2 > 0) ? ((256UL * 100UL) / us2) : 0; /* 0.01 MB/s units */
        printf(" [Test 2] Ramp Burst (256B)   : %d/256 matched | Time: %lu us (~%lu.%02lu MB/s)\r\n",
               256 - err2, (unsigned long)us2,
               (unsigned long)(mbps_x100 / 100UL),
               (unsigned long)(mbps_x100 % 100UL));
    }

    /* Test 3: Simulated Stage 2 Weight Packet (CMD 0x01 + 32 Bytes = 33 Bytes) */
    uint8_t w_tx[33];
    uint8_t w_rx[33];
    int err3 = 0;
    w_tx[0] = 0x01;
    w_rx[0] = 0x00;
    for (int i = 1; i < 33; i++) {
        w_tx[i] = (uint8_t)((i & 1) ? 0xC3 : 0x3C);
        w_rx[i] = 0;
    }

    uint32_t t1 = DWT->CYCCNT;
    int rc3 = scim_hw_spi1_transfer(w_tx, w_rx, 33);
    uint32_t cycles3 = DWT->CYCCNT - t1;
    uint32_t us3 = cycles3 / 160U;

    if (rc3 != 0) {
        printf(" [Test 3] HAL_SPI_TransmitReceive failed!\r\n");
        total_errors += 33;
    } else {
        for (int i = 0; i < 33; i++) {
            if (w_rx[i] != 0x00) {
                all_zero_rx = 0;
            }
            if (w_tx[i] != w_rx[i]) {
                err3++;
            }
        }
        total_errors += err3;
        printf(" [Test 3] Weight Packet (33B) : %d/33 matched | Latency: %lu us\r\n",
               33 - err3, (unsigned long)us3);
    }

    if (total_errors == 0) {
        printf(" [SELFTEST_PASS] 297/297 bytes bit-exact @ 5 MHz SPI1! CN4 hardware ready.\r\n");
    } else {
        if (all_zero_rx) {
            printf(" [HINT] All RX bytes were 0x00 (PULLDOWN). Connect 1 male-to-male jumper:\r\n");
            printf("        CN4 Pin 2 (PE15 MOSI) <---> CN4 Pin 3 (PE14 MISO), then re-run 'T'.\r\n");
        }
        printf(" [SELFTEST_FAIL] Total mismatches: %d / 297 bytes.\r\n", total_errors);
    }
    printf("===================================================================\r\n\r\n");

    return (total_errors == 0) ? 0 : -1;
}

void scim_hw_spi1_run_gpio_toggle_test(void)
{
    printf("\r\n===================================================================\r\n");
    printf(" [CN4 GPIO TOGGLE TEST] Probing Pin 1 (PA4 CS_N) & Pin 8 (PG7 RST_N)\r\n");
    printf(" Attach multimeter black lead to CN4 Pin 5 (GND) & red lead to Pin 1 or Pin 8.\r\n");

    for (int cycle = 1; cycle <= 5; cycle++) {
        HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_RESET);
        printf(" [Cycle %d/5] PA4 (Pin 1) = 0.0V (LOW)  | PG7 (Pin 8) = 0.0V (LOW)\r\n", cycle);
        HAL_Delay(500);

        HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_SET);
        HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_SET);
        printf(" [Cycle %d/5] PA4 (Pin 1) = 3.3V (HIGH) | PG7 (Pin 8) = 3.3V (HIGH)\r\n", cycle);
        HAL_Delay(500);
    }

    /* Restore safe idle HIGH state */
    HAL_GPIO_WritePin(SCIM_CS_PORT, SCIM_CS_PIN, GPIO_PIN_SET);
    HAL_GPIO_WritePin(SCIM_RST_PORT, SCIM_RST_PIN, GPIO_PIN_SET);
    printf(" [GPIO_TEST_DONE] PA4 and PG7 restored to idle HIGH (3.3V).\r\n");
    printf("===================================================================\r\n\r\n");
}
