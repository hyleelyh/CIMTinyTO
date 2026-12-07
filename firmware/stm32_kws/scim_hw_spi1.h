/**
 * @file scim_hw_spi1.h
 * @brief STM32 B-U585I-IOT02A CN4 Pmod Hardware SPI1 Driver & Gate-4 Self-Test.
 *
 * Schematic-Verified Pinout (UM2839 Rev 4 Table 27 p. 35 & TUL PYNQ-Z2 Sheet 3):
 *   CN4 Pin 1 -> PA4  (STMOD+.1_SPI1_NSS  / CS_N)   -> PYNQ-Z2 PMOD A Pin 1 (Y18)
 *   CN4 Pin 2 -> PE15 (STMOD+.1_SPI1_MOSI / MOSI)   -> PYNQ-Z2 PMOD A Pin 2 (Y19)
 *   CN4 Pin 3 -> PE14 (STMOD+.1_SPI1_MISO / MISO)   <- PYNQ-Z2 PMOD A Pin 3 (Y16)
 *   CN4 Pin 4 -> PE13 (STMOD+.1_SPI1_SCK  / SCK)    -> PYNQ-Z2 PMOD A Pin 4 (Y17)
 *   CN4 Pin 5 -> GND  (Common Digital Ground)       == PYNQ-Z2 PMOD A Pin 5 (GND)
 *   CN4 Pin 6 -> 3V3  (DO NOT CONNECT TO FPGA!)
 *   CN4 Pin 7 -> PE4  (STMOD+.1_INT       / BUSY)   <- PYNQ-Z2 PMOD A Pin 7 (U18)
 *   CN4 Pin 8 -> PG7  (STMOD+.1_RST       / RST_N)  -> PYNQ-Z2 PMOD A Pin 8 (U19)
 *
 * Board-Specific Silicon Requirements:
 *   - PH13 (STMOD+.UART2_SPI1_SEL) must be driven LOW (0) to route SPI1 to CN4.
 *   - PG7 resides on STM32U585 VDDIO2 bank, requiring HAL_PWREx_EnableVddIO2().
 */

#ifndef SCIM_HW_SPI1_H
#define SCIM_HW_SPI1_H

#include "stm32u5xx_hal.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Board Analog Switch Mux: LOW = SPI1 routed to CN4 Pmod, HIGH = UART2 */
#define SCIM_MUX_PORT   GPIOH
#define SCIM_MUX_PIN    GPIO_PIN_13

/* CN4 Pin 1: Active-Low Software Chip Select */
#define SCIM_CS_PORT    GPIOA
#define SCIM_CS_PIN     GPIO_PIN_4

/* CN4 Pins 2, 3, 4: Hardware SPI1 (GPIO_AF5_SPI1) */
#define SCIM_SPI_PORT   GPIOE
#define SCIM_SCK_PIN    GPIO_PIN_13
#define SCIM_MISO_PIN   GPIO_PIN_14
#define SCIM_MOSI_PIN   GPIO_PIN_15

/* CN4 Pin 7: Coprocessor BUSY/DONE Status Input */
#define SCIM_BUSY_PORT  GPIOE
#define SCIM_BUSY_PIN   GPIO_PIN_4

/* CN4 Pin 8: Active-Low Coprocessor Hardware Reset Output (Requires VDDIO2) */
#define SCIM_RST_PORT   GPIOG
#define SCIM_RST_PIN    GPIO_PIN_7

/**
 * @brief Initialize PH13 mux, VDDIO2 power rail, CN4 control GPIOs, and SPI1 @ 10 MHz.
 * @return 0 on success, negative error code on HAL initialization failure.
 */
int scim_hw_spi1_init(void);

/**
 * @brief Execute a synchronous full-duplex SPI1 transfer framed by PA4 (CS_N).
 * @param[in]  tx_buf Pointer to transmit byte array (non-NULL).
 * @param[out] rx_buf Optional pointer to receive byte array (may be NULL for TX-only).
 * @param[in]  len    Number of bytes to transfer.
 * @return 0 on success, negative error code on failure or timeout.
 */
int scim_hw_spi1_transfer(const uint8_t *tx_buf, uint8_t *rx_buf, uint16_t len);

/**
 * @brief Drive an active-low reset pulse on PG7 (CN4 Pin 8).
 * @param[in] pulse_ms Reset pulse low duration in milliseconds.
 */
void scim_hw_spi1_reset_pulse(uint32_t pulse_ms);

/**
 * @brief Read current logic level of PE4 (CN4 Pin 7, BUSY status).
 * @return 1 if BUSY is HIGH, 0 if LOW.
 */
int scim_hw_spi1_is_busy(void);

/**
 * @brief Gate-4 standalone 1-wire CN4 loopback diagnostic (Pin 2 MOSI <-> Pin 3 MISO).
 *        Must be run with PYNQ-Z2 disconnected to prove SPI1 hardware before multi-board wiring.
 * @return 0 if all 297 test bytes match bit-for-bit, negative error code otherwise.
 */
int scim_hw_spi1_run_loopback_selftest(void);

/**
 * @brief Slowly toggle PA4 (CN4 Pin 1, CS_N) and PG7 (CN4 Pin 8, RST_N) 5 times (0V <-> 3.3V)
 *        for multimeter / logic analyzer verification (proves VDDIO2 is active).
 */
void scim_hw_spi1_run_gpio_toggle_test(void);

#ifdef __cplusplus
}
#endif

#endif /* SCIM_HW_SPI1_H */
