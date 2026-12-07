/**
  ******************************************************************************
  * @file    main.c
  * @brief   Pillar 6.2 Voice Keyword Spotting on STM32 B-U585I-IOT02A
  *          Target: STM32U585AII6Q (Cortex-M33 @ 160 MHz)
  *          Audio: MP23DB01HP MEMS Mic -> MDF1 Sinc5 Decimation -> 16 kHz PCM
  *          Model: 96-Byte SCIM-16 Macro Simulator with Stationary Weights
  ******************************************************************************
  */

#include "stm32u5xx_hal.h"
#include "b_u585i_iot02a.h"
#include "b_u585i_iot02a_audio.h"
#include "kws_pipeline.h"
#include "kws_weights_embedded.h"
#include "scim_hw_spi1.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

/* Audio Buffer Dimensions */
#define AUDIO_SAMPLE_RATE         16000
#define AUDIO_WINDOW_SAMPLES      16000  /* 1.0 second sliding window */
#define DMA_HALF_BUFFER_SAMPLES   512    /* 32 ms per DMA half-chunk */
#define DMA_FULL_BUFFER_SAMPLES   (DMA_HALF_BUFFER_SAMPLES * 2) /* 1024 samples */

/* Hardware DMA Buffer in SRAM */
static int16_t s_dma_audio_buf[DMA_FULL_BUFFER_SAMPLES] __attribute__((aligned(32)));

/* 1-Second Sliding Window Buffer */
static int16_t s_audio_sliding_window[AUDIO_WINDOW_SAMPLES];

/* Ping-Pong Transfer Flags */
volatile uint32_t g_dma_half_cplt = 0;
volatile uint32_t g_dma_full_cplt = 0;
volatile uint32_t g_button_pressed = 0;

/* Active Model Selection (0 = 4-Class, 1 = 6-Class) */
static int s_active_model_idx = 1; /* Default to 6-Class */
static const KWSConfig_t *s_active_config = &kws_config_6class;
static int s_quiet_mode = 0;       /* 1 = Suppress VU-meter/audio prints for host parity scripts */

/* Spectrogram Streaming Protocol for Remote Calibration & Voice Enrollment */
static int s_capture_mode = 0;        /* 0 = Normal, 1 = Armed for Speech, 2 = Armed for Silence */
static int s_speech_active_count = 0; /* Consecutive chunks with RMS > 200 */
static uint32_t s_speech_peak_rms = 0;

/* Private Function Prototypes */
static void SystemClock_Config(void);
static void CACHE_Enable(void);
static void DWT_Init(void);
static void Print_Banner(void);
static uint32_t Compute_RMS(const int16_t *samples, int count);
static void Print_VU_Meter(uint32_t rms, int is_silent);
static void Transmit_Spectrogram_Frame(const uint8_t spec[KWS_NUM_MEL_BINS][KWS_NUM_FRAMES], uint32_t peak_rms);
static int Read_Uart_Byte_Timeout(uint8_t *out, uint32_t timeout_ms);
static int Hex_Nibble(uint8_t ch);
static void Run_FPGA_Ping_Smoke_Test(void);
static void Handle_Host_Vector_Command(void);

/**
  * @brief Retarget printf to COM1 Virtual COM Port (USART1 @ 115,200 baud).
  */
int _write(int file, char *ptr, int len)
{
    (void)file;
    HAL_UART_Transmit(&hcom_uart[COM1], (uint8_t *)ptr, len, 5000);
    return len;
}

/**
  * @brief Main application entry point.
  */
int main(void)
{
    /* 1. Reset of all peripherals, Initialize Flash interface and Systick */
    HAL_Init();

    /* 2. Configure Instruction Cache for zero-wait-state Flash execution */
    CACHE_Enable();

    /* 3. Configure System Clock: MSI (4 MHz) -> PLL -> SYSCLK 160 MHz */
    SystemClock_Config();

    /* 4. Enable DWT cycle counter for microsecond profiling */
    DWT_Init();

    /* 5. Initialize Board LEDs and User Button */
    BSP_LED_Init(LED_GREEN);
    BSP_LED_Init(LED_RED);
    BSP_PB_Init(BUTTON_USER, BUTTON_MODE_EXTI);

    /* Diagnostic LED Self-Test: 3 alternating flashes so user physically sees both LEDs */
    for (int i = 0; i < 3; i++) {
        BSP_LED_On(LED_GREEN);
        BSP_LED_Off(LED_RED);
        HAL_Delay(120);
        BSP_LED_Off(LED_GREEN);
        BSP_LED_On(LED_RED);
        HAL_Delay(120);
    }
    BSP_LED_Off(LED_GREEN);
    BSP_LED_Off(LED_RED);

    /* 6. Initialize COM1 Virtual COM Port (115,200 baud, 8N1) */
    COM_InitTypeDef com_init = {
        .BaudRate = 115200,
        .WordLength = COM_WORDLENGTH_8B,
        .StopBits = COM_STOPBITS_1,
        .Parity = COM_PARITY_NONE,
        .HwFlowCtl = COM_HWCONTROL_NONE
    };
    BSP_COM_Init(COM1, &com_init);

    /* 7. Print Hardware Startup Banner */
    Print_Banner();

    /* 7b. Initialize CN4 Pmod SPI1 Master & Auto-Detect PYNQ-Z2 Stage 2 FPGA */
    if (scim_hw_spi1_init() == 0) {
        printf("[INIT] CN4 Pmod SPI1 Master initialized (5 MHz, Mode 0, PH13=LOW, VDDIO2=ON).\r\n");
        scim_hw_spi1_reset_pulse(2);
        HAL_Delay(2);

        uint8_t fpga_id[4] = {0};
        uint8_t fpga_status = 0;
        if (scim_fpga_ping(fpga_id, &fpga_status) == 0) {
            scim_set_backend(SCIM_BACKEND_FPGA_SPI);
            printf("[INIT] PYNQ-Z2 FPGA DETECTED (ID: %02X %02X %02X %02X, Status: 0x%02X) -> Hardware Co-Emulation ACTIVE!\r\n",
                   fpga_id[0], fpga_id[1], fpga_id[2], fpga_id[3], fpga_status);
        } else {
            scim_set_backend(SCIM_BACKEND_CPU_SIM);
            printf("[INIT] PYNQ-Z2 FPGA not detected on CN4 (ID: %02X %02X %02X %02X) -> Stage 1 CPU Sim fallback.\r\n",
                   fpga_id[0], fpga_id[1], fpga_id[2], fpga_id[3]);
        }
    } else {
        printf("[WARN] CN4 Pmod SPI1 Master init failed; Stage 1 audio continues.\r\n");
    }

    /* 8. Initialize Audio IN Driver (Digital MEMS Mic 1, 16 kHz, 16-bit) */
    printf("[INIT] Configuring MDF1 Sinc5 Decimation Filter (D=176)...\r\n");
    BSP_AUDIO_Init_t audio_init = {
        .Device = AUDIO_IN_DEVICE_DIGITAL_MIC1,
        .SampleRate = AUDIO_FREQUENCY_16K,
        .BitsPerSample = AUDIO_RESOLUTION_16B,
        .ChannelsNbr = 1,
        .Volume = 100
    };

    if (BSP_AUDIO_IN_Init(0, &audio_init) != BSP_ERROR_NONE) {
        printf("[ERROR] BSP_AUDIO_IN_Init failed! Halting.\r\n");
        BSP_LED_On(LED_RED);
        while (1);
    }
    printf("[INIT] Audio IN initialized successfully.\r\n");

    /* 9. Zero audio buffers */
    memset(s_dma_audio_buf, 0, sizeof(s_dma_audio_buf));
    memset(s_audio_sliding_window, 0, sizeof(s_audio_sliding_window));

    /* 10. Start Continuous DMA Audio Streaming */
    printf("[INIT] Starting Circular DMA Stream into SRAM (%d bytes)...\r\n", (int)sizeof(s_dma_audio_buf));
    if (BSP_AUDIO_IN_Record(0, (uint8_t *)s_dma_audio_buf, sizeof(s_dma_audio_buf)) != BSP_ERROR_NONE) {
        printf("[ERROR] BSP_AUDIO_IN_Record failed! Halting.\r\n");
        BSP_LED_On(LED_RED);
        while (1);
    }

    /* Discard initial 200 ms settling transient (Sinc5 filter pipeline fill) */
    HAL_Delay(200);
    g_dma_half_cplt = 0;
    g_dma_full_cplt = 0;

    printf("[READY] Real-Time Acoustic Inference Running! Speak into board mics.\r\n");
    printf("[INFO] Press USER Button (B3) to toggle 4-Class <-> 6-Class model.\r\n\r\n");

    /* Baseline noise threshold in RMS counts (Room noise floor is ~50-95, 160 captures soft & unvoiced speech) */
    uint32_t silence_rms_threshold = 160; 
    uint32_t frame_counter = 0;
    int32_t logits[SCIM_COLS];
    int match_hold_hops = 0;
    int match_is_stop = 0;

    /* Main Audio Processing Loop */
    while (1)
    {
        const int16_t *new_samples = NULL;

        /* Check for User Button Toggle */
        if (g_button_pressed) {
            g_button_pressed = 0;
            s_active_model_idx = 1 - s_active_model_idx;
            s_active_config = (s_active_model_idx == 0) ? &kws_config_4class : &kws_config_6class;

            /* Visual confirmation on button press: flash both LEDs briefly */
            BSP_LED_On(LED_GREEN);
            BSP_LED_On(LED_RED);
            HAL_Delay(150);
            BSP_LED_Off(LED_GREEN);
            BSP_LED_Off(LED_RED);

            printf("\r\n>>> [SWITCH] Active Model Changed to: %s (%d Classes) <<<\r\n\r\n",
                   (s_active_model_idx == 0) ? "KWS-SCIM-16 (4-Class)" : "KWS-SCIM-16 (6-Class)",
                   s_active_config->num_classes);
        }

        /* Check Serial Command for Remote Calibration / Stage 2 Diagnostics (ORE-Safe Non-Blocking) */
        if (__HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_ORE) ||
            __HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_FE)  ||
            __HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_NE)) {
            __HAL_UART_CLEAR_FLAG(&hcom_uart[COM1], UART_CLEAR_OREF | UART_CLEAR_FEF | UART_CLEAR_NEF);
        }
        if (__HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_RXNE)) {
            uint8_t rx_cmd = (uint8_t)(hcom_uart[COM1].Instance->RDR & 0xFFU);
            if (rx_cmd == 'C' || rx_cmd == 'c') {
                s_capture_mode = 1;
                s_speech_active_count = 0;
                s_speech_peak_rms = 0;
                printf("\r\n>>> [CAPTURE_ARMED] Waiting for speech utterance (speak keyword now)... <<<\r\n");
            } else if (rx_cmd == 'S' || rx_cmd == 's') {
                /* Immediate Silence Frame Capture */
                uint8_t spec[KWS_NUM_MEL_BINS][KWS_NUM_FRAMES];
                const int16_t *recent_audio = &s_audio_sliding_window[AUDIO_WINDOW_SAMPLES - KWS_TOTAL_WINDOW_SAMPLES];
                kws_mfcc_extract_spectrogram(recent_audio, KWS_TOTAL_WINDOW_SAMPLES, spec);
                Transmit_Spectrogram_Frame(spec, 50);
            } else if (rx_cmd == 'T' || rx_cmd == 't') {
                scim_hw_spi1_run_loopback_selftest();
            } else if (rx_cmd == 'G' || rx_cmd == 'g') {
                scim_hw_spi1_run_gpio_toggle_test();
            } else if (rx_cmd == 'P' || rx_cmd == 'p') {
                Run_FPGA_Ping_Smoke_Test();
            } else if (rx_cmd == 'R' || rx_cmd == 'r') {
                scim_hw_spi1_reset_pulse(2);
                HAL_Delay(2);
                printf("[FPGA_RESET_OK]\r\n");
            } else if (rx_cmd == 'Q' || rx_cmd == 'q') {
                s_quiet_mode = 1 - s_quiet_mode;
                printf("[QUIET_MODE] %d\r\n", s_quiet_mode);
            } else if (rx_cmd == 'F' || rx_cmd == 'f') {
                if (scim_get_backend() == SCIM_BACKEND_CPU_SIM) {
                    uint8_t fpga_id[4] = {0};
                    uint8_t fpga_st = 0;
                    if (scim_fpga_ping(fpga_id, &fpga_st) == 0) {
                        scim_set_backend(SCIM_BACKEND_FPGA_SPI);
                        printf("[BACKEND] SCIM_BACKEND_FPGA_SPI (ID: %02X %02X %02X %02X, Status: 0x%02X)\r\n",
                               fpga_id[0], fpga_id[1], fpga_id[2], fpga_id[3], fpga_st);
                    } else {
                        printf("[BACKEND] FPGA Ping failed (%02X %02X %02X %02X) -> staying on CPU_SIM\r\n",
                               fpga_id[0], fpga_id[1], fpga_id[2], fpga_id[3]);
                    }
                } else {
                    scim_set_backend(SCIM_BACKEND_CPU_SIM);
                    printf("[BACKEND] SCIM_BACKEND_CPU_SIM\r\n");
                }
            } else if (rx_cmd == 'V') {
                Handle_Host_Vector_Command();
            }
        }

        /* Check DMA Ping-Pong Completion */
        if (g_dma_half_cplt) {
            g_dma_half_cplt = 0;
            new_samples = &s_dma_audio_buf[0];
        } else if (g_dma_full_cplt) {
            g_dma_full_cplt = 0;
            new_samples = &s_dma_audio_buf[DMA_HALF_BUFFER_SAMPLES];
        }

        if (new_samples == NULL) {
            continue;
        }

        /* Keep UART RX loop <1 us during host parity streaming (avoids 31 KB memmove ORE) */
        if (s_quiet_mode) {
            continue;
        }

        /* Shift sliding window left by 512 samples and append new audio with DC offset removal */
        int64_t chunk_sum = 0;
        for (int i = 0; i < DMA_HALF_BUFFER_SAMPLES; i++) {
            chunk_sum += new_samples[i];
        }
        int16_t dc_bias = (int16_t)(chunk_sum / DMA_HALF_BUFFER_SAMPLES);

        memmove(s_audio_sliding_window, 
                &s_audio_sliding_window[DMA_HALF_BUFFER_SAMPLES], 
                (AUDIO_WINDOW_SAMPLES - DMA_HALF_BUFFER_SAMPLES) * sizeof(int16_t));
        
        for (int i = 0; i < DMA_HALF_BUFFER_SAMPLES; i++) {
            s_audio_sliding_window[AUDIO_WINDOW_SAMPLES - DMA_HALF_BUFFER_SAMPLES + i] = 
                new_samples[i] - dc_bias;
        }

        frame_counter++;

        /* Compute AC-RMS (standard deviation) of the newest 512-sample chunk */
        uint32_t current_rms = Compute_RMS(new_samples, DMA_HALF_BUFFER_SAMPLES);
        int is_silent = (current_rms < silence_rms_threshold);

        /* Check Spectrogram Capture Trigger for Calibration */
        if (s_capture_mode == 1) {
            if (current_rms > 200) {
                s_speech_active_count++;
                if (current_rms > s_speech_peak_rms) {
                    s_speech_peak_rms = current_rms;
                }
            } else if (s_speech_active_count >= 3) {
                /* Utterance finished (speech active for at least 3 chunks = 96 ms, now decayed) */
                uint8_t spec[KWS_NUM_MEL_BINS][KWS_NUM_FRAMES];
                const int16_t *recent_audio = &s_audio_sliding_window[AUDIO_WINDOW_SAMPLES - KWS_TOTAL_WINDOW_SAMPLES];
                kws_mfcc_extract_spectrogram(recent_audio, KWS_TOTAL_WINDOW_SAMPLES, spec);
                Transmit_Spectrogram_Frame(spec, s_speech_peak_rms);
                s_capture_mode = 0;
                s_speech_active_count = 0;
                s_speech_peak_rms = 0;
            }
        }

        /* Only run inference every 3 chunks (~96 ms hop) to conserve CPU cycles */
        if (frame_counter % 3 != 0 || s_quiet_mode) {
            continue;
        }

        /* Display Live VU-Meter with Active Compute Backend Tag */
        const char *be = (scim_get_backend() == SCIM_BACKEND_FPGA_SPI) ? "FPGA" : "CPU ";
        Print_VU_Meter(current_rms, is_silent);

        if (is_silent) {
            /* Silence Gating: Zero dynamic power in macro */
            if (match_hold_hops > 0) {
                match_hold_hops--;
                if (match_is_stop) {
                    BSP_LED_On(LED_RED);
                    BSP_LED_Off(LED_GREEN);
                } else {
                    BSP_LED_On(LED_GREEN);
                    BSP_LED_Off(LED_RED);
                }
            } else {
                BSP_LED_Off(LED_GREEN);
                BSP_LED_Off(LED_RED);
            }
            printf(" | [%s] Mode: IDLE (P_dyn = 0 W)\r\n", be);
        } else {
            /* Voice Active: Run SCIM Neural Network Inference on most recent 10,400 samples (zero latency) */
            uint32_t t_start = DWT->CYCCNT;
            const int16_t *recent_audio = &s_audio_sliding_window[AUDIO_WINDOW_SAMPLES - KWS_TOTAL_WINDOW_SAMPLES];
            int pred_class = kws_pipeline_run(s_active_config, recent_audio, logits);
            uint32_t cycles = DWT->CYCCNT - t_start;
            uint32_t latency_us = cycles / 160; /* 160 MHz */

            const char *class_name = kws_pipeline_get_class_name(s_active_config, pred_class);
            int32_t score = logits[pred_class];
            int32_t unknown_score = (s_active_config->num_classes > 1) ? logits[1] : 0;

            /* Confident Keyword Detected: Class >= 2 with positive margin (+2) over 'unknown' and score > 0 */
            int is_match = (pred_class >= 2 && score > 0 && score > unknown_score + 2);

            if (is_match) {
                match_hold_hops = 8; /* Hold match indicator for ~768 ms */
                if (strcmp(class_name, "stop") == 0) {
                    match_is_stop = 1;
                    BSP_LED_On(LED_RED);
                    BSP_LED_Off(LED_GREEN);
                } else {
                    match_is_stop = 0;
                    BSP_LED_On(LED_GREEN);
                    BSP_LED_Off(LED_RED);
                }
                printf(" | [%s] [MATCH] >> %-5s << (Score: %3ld, Latency: %3ld us) | Logits: [", 
                       be, class_name, (long)score, (long)latency_us);
            } else {
                /* General voice activity */
                if (match_hold_hops > 0) {
                    match_hold_hops--;
                    if (match_is_stop) {
                        BSP_LED_On(LED_RED);
                        BSP_LED_Off(LED_GREEN);
                    } else {
                        BSP_LED_On(LED_GREEN);
                        BSP_LED_Off(LED_RED);
                    }
                } else {
                    /* Red LED signals voice acoustic detection */
                    BSP_LED_Off(LED_GREEN);
                    BSP_LED_On(LED_RED);
                }
                printf(" | [%s] [VOICE]    %-5s    (Score: %3ld, Latency: %3ld us) | Logits: [", 
                       be, class_name, (long)score, (long)latency_us);
            }

            for (int k = 0; k < s_active_config->num_classes; k++) {
                printf("%s:%ld%s", s_active_config->class_names[k], (long)logits[k],
                       (k < s_active_config->num_classes - 1) ? ", " : "");
            }
            printf("]\r\n");
        }
    }
}

/**
  * @brief Compute AC Root Mean Square (RMS / standard deviation) of audio frame.
  */
static uint32_t Compute_RMS(const int16_t *samples, int count)
{
    if (count <= 0) return 0;
    int64_t sum = 0;
    for (int i = 0; i < count; i++) {
        sum += samples[i];
    }
    int32_t mean = (int32_t)(sum / count);

    uint64_t sum_sq = 0;
    for (int i = 0; i < count; i++) {
        int32_t val = (int32_t)samples[i] - mean;
        sum_sq += (uint64_t)(val * val);
    }
    return (uint32_t)sqrtf((float)(sum_sq / count));
}

/**
  * @brief Print dynamic ASCII VU-Meter to serial terminal.
  */
static void Print_VU_Meter(uint32_t rms, int is_silent)
{
    int bars = (int)(rms / 250);
    if (bars > 20) bars = 20;

    char bar_str[24];
    for (int i = 0; i < 20; i++) {
        bar_str[i] = (i < bars) ? '#' : '.';
    }
    bar_str[20] = '\0';

    printf("[%s] RMS: %4lu", bar_str, (unsigned long)rms);
    (void)is_silent;
}

/**
  * @brief Print Startup Banner with IC Specifications.
  */
static void Print_Banner(void)
{
    printf("\r\n");
    printf("===================================================================\r\n");
    printf("   CIMTinyTO Pillar 6.2: Real-Time Voice Keyword Spotting (KWS)   \r\n");
    printf("   STMicroelectronics B-U585I-IOT02A Discovery Kit Bring-Up       \r\n");
    printf("===================================================================\r\n");
    printf(" [Silicon Core]    STM32U585AII6Q ARM Cortex-M33 @ 160 MHz         \r\n");
    printf(" [Audio Ingest]    Dual MP23DB01HP MEMS (MDF1 Hardware Sinc5, 16kHz)\r\n");
    printf(" [CIM Coprocessor] KWS-SCIM-16 Macro Simulator (Stationary Weights) \r\n");
    printf(" [Classification]  Active: 6-Class (silence, unknown, yes, no, stop, go)\r\n");
    printf(" [Visual Signals]  LD7 (Green): YES/NO/GO | LD8 (Red): STOP        \r\n");
    printf(" [Stage 2 Diag]    'T'=Loopback | 'G'=GPIO | 'P'=FPGA Smoke | 'F'=Backend | 'Q'=Quiet\r\n");
    printf("===================================================================\r\n\r\n");
}

/**
  * @brief Initialize ARM Cortex-M33 DWT cycle counter.
  */
static void DWT_Init(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

/**
  * @brief Enable STM32U5 Instruction Cache.
  */
static void CACHE_Enable(void)
{
    HAL_ICACHE_Enable();
}

/**
  * @brief System Clock Configuration (160 MHz via PLL from MSI 4 MHz).
  */
static void SystemClock_Config(void)
{
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1);
    HAL_PWREx_ConfigSupply(PWR_SMPS_SUPPLY);
    __HAL_RCC_PWR_CLK_DISABLE();

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_MSI;
    RCC_OscInitStruct.MSIState = RCC_MSI_ON;
    RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_4; /* 4 MHz */
    RCC_OscInitStruct.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_MSI;
    RCC_OscInitStruct.PLL.PLLMBOOST = RCC_PLLMBOOST_DIV1;
    RCC_OscInitStruct.PLL.PLLM = 1;
    RCC_OscInitStruct.PLL.PLLN = 80;
    RCC_OscInitStruct.PLL.PLLR = 2;
    RCC_OscInitStruct.PLL.PLLP = 2;
    RCC_OscInitStruct.PLL.PLLQ = 2;
    RCC_OscInitStruct.PLL.PLLFRACN = 0;

    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
        while (1);
    }

    RCC_ClkInitStruct.ClockType = (RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | 
                                   RCC_CLOCKTYPE_PCLK1  | RCC_CLOCKTYPE_PCLK2 | 
                                   RCC_CLOCKTYPE_PCLK3);
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
    RCC_ClkInitStruct.APB3CLKDivider = RCC_HCLK_DIV1;

    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK) {
        while (1);
    }
}

/**
  * @brief Audio Half Transfer Callback from MDF GPDMA.
  */
void BSP_AUDIO_IN_HalfTransfer_CallBack(uint32_t Instance)
{
    (void)Instance;
    g_dma_half_cplt = 1;
}

/**
  * @brief Audio Transfer Complete Callback from MDF GPDMA.
  */
void BSP_AUDIO_IN_TransferComplete_CallBack(uint32_t Instance)
{
    (void)Instance;
    g_dma_full_cplt = 1;
}

/**
  * @brief Audio Error Callback.
  */
void BSP_AUDIO_IN_Error_CallBack(uint32_t Instance)
{
    (void)Instance;
    BSP_LED_On(LED_RED);
}

/**
  * @brief User Push-Button Callback (PC13).
  */
void BSP_PB_Callback(Button_TypeDef Button)
{
    if (Button == BUTTON_USER) {
        g_button_pressed = 1;
    }
}

/**
  * @brief Transmit 512-byte raw Mel-spectrogram packet over USART1 with framing & checksum.
  */
static void Transmit_Spectrogram_Frame(const uint8_t spec[KWS_NUM_MEL_BINS][KWS_NUM_FRAMES], uint32_t peak_rms)
{
    uint8_t header[6] = { 0xAA, 0x55, 0x43, 0x41, 0x00, 0x02 }; /* Magic (0xAA554341) + Len 512 (0x0200 LE) */
    uint8_t footer[2] = { 0x55, 0xAA };
    uint8_t checksum = 0;
    
    const uint8_t *payload = (const uint8_t *)spec;
    for (int i = 0; i < 512; i++) {
        checksum ^= payload[i];
    }
    
    HAL_UART_Transmit(&hcom_uart[COM1], header, sizeof(header), 1000);
    HAL_UART_Transmit(&hcom_uart[COM1], (uint8_t *)payload, 512, 2000);
    HAL_UART_Transmit(&hcom_uart[COM1], &checksum, 1, 500);
    HAL_UART_Transmit(&hcom_uart[COM1], footer, sizeof(footer), 500);
    
    printf("\r\n>>> [CAPTURE_COMPLETE] 512-byte Mel Spectrogram dumped successfully (Peak RMS: %lu). <<<\r\n", (unsigned long)peak_rms);
}

static int Read_Uart_Byte_Timeout(uint8_t *out, uint32_t timeout_ms)
{
    uint32_t t0 = HAL_GetTick();
    while ((HAL_GetTick() - t0) < timeout_ms) {
        if (__HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_ORE) ||
            __HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_FE)  ||
            __HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_NE)) {
            __HAL_UART_CLEAR_FLAG(&hcom_uart[COM1], UART_CLEAR_OREF | UART_CLEAR_FEF | UART_CLEAR_NEF);
        }
        if (__HAL_UART_GET_FLAG(&hcom_uart[COM1], UART_FLAG_RXNE)) {
            *out = (uint8_t)(hcom_uart[COM1].Instance->RDR & 0xFFU);
            return 0;
        }
    }
    return -1;
}

static int Hex_Nibble(uint8_t ch)
{
    if (ch >= '0' && ch <= '9') return (int)(ch - '0');
    if (ch >= 'a' && ch <= 'f') return (int)(ch - 'a' + 10);
    if (ch >= 'A' && ch <= 'F') return (int)(ch - 'A' + 10);
    return -1;
}

/**
  * @brief Smoke-test PYNQ-Z2 FPGA Stage 2 bridge over CN4 SPI1 with 3 RTL golden vectors.
  */
static void Run_FPGA_Ping_Smoke_Test(void)
{
    uint8_t fpga_id[4] = {0};
    uint8_t fpga_st = 0;
    uint8_t w_buf[32];
    uint8_t a_buf[16];
    int16_t y_out[16];
    uint32_t us = 0;
    int pass = 1;

    printf("\r\n===================================================================\r\n");
    printf(" [STAGE 2 FPGA PING & SMOKE TEST] CN4 SPI1 @ 5 MHz <-> PYNQ-Z2\r\n");

    scim_hw_spi1_reset_pulse(2);
    HAL_Delay(2);

    if (scim_fpga_ping(fpga_id, &fpga_st) != 0) {
        printf(" [PING] FAIL: got %02X %02X %02X %02X (expected 5A C1 16 02), Status=0x%02X\r\n",
               fpga_id[0], fpga_id[1], fpga_id[2], fpga_id[3], fpga_st);
        printf(" [FPGA_PING_FAIL]\r\n");
        printf("===================================================================\r\n\r\n");
        return;
    }
    printf(" [PING] OK: ID=%02X %02X %02X %02X | Status=0x%02X\r\n",
           fpga_id[0], fpga_id[1], fpga_id[2], fpga_id[3], fpga_st);

    /* Case 1: MODE1_ALL_POS_128 -> expected ch0..3 = 2054 */
    memset(w_buf, 0xFF, sizeof(w_buf));
    memset(a_buf, 128, sizeof(a_buf));
    if (scim_fpga_load_weights_raw(w_buf) != 0 || scim_fpga_compute_raw(0x02U, a_buf, y_out, &us) != 0) {
        pass = 0;
    } else {
        printf(" [Test 1 MODE1_ALL_POS_128] us=%lu y=%d,%d,%d,%d (exp: 2054)\r\n",
               (unsigned long)us, y_out[0], y_out[1], y_out[2], y_out[3]);
        if (y_out[0] != 2054 || y_out[1] != 2054) pass = 0;
    }

    /* Case 2: MODE1_CHECKERBOARD -> expected ch0=2039, ch1=-2039 */
    for (int i = 0; i < 32; i++) w_buf[i] = (i & 1) ? 0x55U : 0xAAU;
    for (int i = 0; i < 16; i++) a_buf[i] = (uint8_t)(i * 16 + 7);
    if (scim_fpga_load_weights_raw(w_buf) != 0 || scim_fpga_compute_raw(0x02U, a_buf, y_out, &us) != 0) {
        pass = 0;
    } else {
        printf(" [Test 2 MODE1_CHECKERBOARD] us=%lu y=%d,%d,%d,%d (exp: 2039,-2039)\r\n",
               (unsigned long)us, y_out[0], y_out[1], y_out[2], y_out[3]);
        if (y_out[0] != 2039 || y_out[1] != -2039) pass = 0;
    }

    /* Case 3: MODE0_UNIPOLAR_EVEN -> expected ch0..3 = 1608 */
    memset(w_buf, 0xFF, sizeof(w_buf));
    for (int i = 0; i < 16; i++) a_buf[i] = ((i & 1) == 0) ? 200U : 0U;
    if (scim_fpga_load_weights_raw(w_buf) != 0 || scim_fpga_compute_raw(0x05U, a_buf, y_out, &us) != 0) {
        pass = 0;
    } else {
        printf(" [Test 3 MODE0_UNIPOLAR_EVEN] us=%lu y=%d,%d,%d,%d (exp: 1608)\r\n",
               (unsigned long)us, y_out[0], y_out[1], y_out[2], y_out[3]);
        if (y_out[0] != 1608 || y_out[1] != 1608) pass = 0;
    }

    if (pass) {
        printf(" [FPGA_PING_PASS] All 3 hardware RTL checks matched 0 LSB!\r\n");
    } else {
        printf(" [FPGA_PING_FAIL]\r\n");
    }
    printf("===================================================================\r\n\r\n");
}

/**
  * @brief Execute 1 host-supplied test vector (49 bytes = 98 hex chars: cmd + 32B W + 16B act).
  */
static void Handle_Host_Vector_Command(void)
{
    uint8_t pkt[49];
    int byte_idx = 0;

    while (byte_idx < 49) {
        uint8_t c_hi = 0;
        uint8_t c_lo = 0;

        /* Read high nibble (skip whitespace/newlines) */
        do {
            if (Read_Uart_Byte_Timeout(&c_hi, 500U) != 0) {
                printf("[VEC_ERR] code=-10\r\n");
                return;
            }
        } while (c_hi == ' ' || c_hi == '\r' || c_hi == '\n' || c_hi == '\t');

        /* Read low nibble */
        do {
            if (Read_Uart_Byte_Timeout(&c_lo, 500U) != 0) {
                printf("[VEC_ERR] code=-10\r\n");
                return;
            }
        } while (c_lo == ' ' || c_lo == '\r' || c_lo == '\n' || c_lo == '\t');

        int hi = Hex_Nibble(c_hi);
        int lo = Hex_Nibble(c_lo);
        if (hi < 0 || lo < 0) {
            printf("[VEC_ERR] code=-11\r\n");
            return;
        }
        pkt[byte_idx++] = (uint8_t)((hi << 4) | lo);
    }

    int16_t y_out[SCIM_COLS];
    uint32_t us = 0;
    int rc = scim_fpga_load_weights_raw(&pkt[1]);
    if (rc != 0) {
        printf("[VEC_ERR] code=%d\r\n", rc);
        return;
    }
    rc = scim_fpga_compute_raw(pkt[0], &pkt[33], y_out, &us);
    if (rc != 0) {
        printf("[VEC_ERR] code=%d\r\n", rc);
        return;
    }

    printf("[VEC_RES] us=%lu y=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\r\n",
           (unsigned long)us,
           y_out[0], y_out[1], y_out[2], y_out[3],
           y_out[4], y_out[5], y_out[6], y_out[7],
           y_out[8], y_out[9], y_out[10], y_out[11],
           y_out[12], y_out[13], y_out[14], y_out[15]);
}
