/**
 * @file stm32u5xx_it.c
 * @brief Interrupt Service Routines for KWS on STM32 B-U585I-IOT02A.
 */

#include "stm32u5xx_hal.h"
#include "stm32u5xx_it.h"
#include "b_u585i_iot02a.h"
#include "b_u585i_iot02a_audio.h"

extern __IO uint32_t UserButtonPressed;

void NMI_Handler(void)
{
}

void HardFault_Handler(void)
{
    while (1) {
    }
}

void MemManage_Handler(void)
{
    while (1) {
    }
}

void BusFault_Handler(void)
{
    while (1) {
    }
}

void UsageFault_Handler(void)
{
    while (1) {
    }
}

void SVC_Handler(void)
{
}

void DebugMon_Handler(void)
{
}

void PendSV_Handler(void)
{
}

void SysTick_Handler(void)
{
    HAL_IncTick();
}

/**
 * @brief GPDMA1 Channel 6 handles MDF1 digital microphone 1 stream.
 */
void GPDMA1_Channel6_IRQHandler(void)
{
    BSP_AUDIO_IN_IRQHandler(0, AUDIO_IN_DEVICE_DIGITAL_MIC1);
}

/**
 * @brief GPDMA1 Channel 0 handles MDF1 digital microphone 2 stream.
 */
void GPDMA1_Channel0_IRQHandler(void)
{
    BSP_AUDIO_IN_IRQHandler(0, AUDIO_IN_DEVICE_DIGITAL_MIC2);
}

/**
 * @brief EXTI line 13 handles User Button (PC13).
 */
void EXTI13_IRQHandler(void)
{
    BSP_PB_IRQHandler(BUTTON_USER);
}
