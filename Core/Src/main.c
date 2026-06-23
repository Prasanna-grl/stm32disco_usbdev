/*
 * Main Application
 * USB PD Sniffer - CC1 and CC2 capture
 */

#include "main.h"
#include "sniffer.h"
#include "stm32f0xx_hal.h"
#include "stm32f0xx_hal_gpio.h"
#include "usb_device.h"

/* Timer and DMA handles */
TIM_HandleTypeDef htim1;         // CC1 capture
TIM_HandleTypeDef htim2;         // CC2 capture
DMA_HandleTypeDef hdma_tim1_ch1; // CC1 DMA (Channel 6 after remapping)
DMA_HandleTypeDef hdma_tim2_ch4; // CC2 DMA (Channel 7)
COMP_HandleTypeDef hcomp1;       // CC1 comparator
COMP_HandleTypeDef hcomp2;       // CC2 comparator

/* Private function prototypes */
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_COMP1_Init(void);
static void MX_COMP2_Init(void);
static void MX_TIM1_Init(void);
static void MX_TIM2_Init(void);
static void MX_SYSCFG_Init(void);

/**
 * @brief  The application entry point.
 */
int main(void) {
  /* MCU Configuration */
  HAL_Init();
  SystemClock_Config();

  /* Enable clocks */
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();
  __HAL_RCC_SYSCFG_CLK_ENABLE();

  /* Initialize peripherals */
  MX_SYSCFG_Init(); // DMA remapping must be done first
  MX_GPIO_Init();
  MX_TIM1_Init();  // CC1 timer
  MX_TIM2_Init();  // CC2 timer
  MX_COMP1_Init(); // CC1 comparator
  MX_COMP2_Init(); // CC2 comparator

  /* Initialize USB Device */
  MX_USB_DEVICE_Init();

  MX_USB_ENUM_Complete();

  /* Initialize sniffer module */
  sniffer_init();

  HAL_Delay(10);

  /* Start DMA capture */
  sniffer_start_capture();

  /* Main loop - process filled buffers and prepare USB packets */
  while (1) {
    /* Process sniffer buffers */
    sniffer_task();

    /* Small delay to prevent busy waiting */
    // HAL_Delay(1);
    if (!sniffer_get_dma_status()) {
      __WFI(); /* CPU sleeps until next IRQ (DMA, USB, SysTick) */
               /* Wakes IMMEDIATELY when DMA fires → zero latency */
               /* USB IRQ fires normally during sleep → enumeration OK */
    }
  }
}

/**
 * @brief Initialize SYSCFG and enable DMA remapping
 */
static void MX_SYSCFG_Init(void) {
  /* Bit 28: TIM1_CH1/CC1 + TIM1_CH2/CC2 → both DMA1 Ch6 */
  /* Bit 29: TIM2_CH4/CC4 + TIM2_CH2/CC2 → both DMA1 Ch7 */
  SYSCFG->CFGR1 |= (1u << 28) | (1u << 29);
}
/**
 * @brief GPIO initialization
 */
static void MX_GPIO_Init(void) {
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  /* Configure LED - PC6 (LD3 Red) as output */
  GPIO_InitStruct.Pin = GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /* PA1: Comparator input (CC1 line) */
  GPIO_InitStruct.Pin = GPIO_PIN_1;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /* PA3: Comparator input (CC2 line) */
  GPIO_InitStruct.Pin = GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
}

/**
 * @brief TIM1 MSP initialization - DMA configuration for CC1
 */
void HAL_TIM_IC_MspInit(TIM_HandleTypeDef *htim_ic) {
  if (htim_ic->Instance == TIM1) {
    __HAL_RCC_TIM1_CLK_ENABLE();

    /* DMA configuration for TIM1_CH1 (CC1) */
    /* After remapping, TIM1_CH1 uses DMA1_Channel6 */
    hdma_tim1_ch1.Instance = DMA1_Channel6;
    hdma_tim1_ch1.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma_tim1_ch1.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_tim1_ch1.Init.MemInc = DMA_MINC_ENABLE;
    hdma_tim1_ch1.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_tim1_ch1.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    hdma_tim1_ch1.Init.Mode = DMA_CIRCULAR;
    hdma_tim1_ch1.Init.Priority = DMA_PRIORITY_HIGH;

    if (HAL_DMA_Init(&hdma_tim1_ch1) != HAL_OK) {
      Error_Handler();
    }

    /* Link DMA to timer */
    __HAL_LINKDMA(htim_ic, hdma[TIM_DMA_ID_CC1], hdma_tim1_ch1);

    /* Enable DMA interrupt (shared with TIM2) */
    HAL_NVIC_SetPriority(DMA1_Channel4_5_6_7_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel4_5_6_7_IRQn);
  } else if (htim_ic->Instance == TIM2) {
    __HAL_RCC_TIM2_CLK_ENABLE();

    /* DMA configuration for TIM2_CH4 (CC2) */
    /* TIM2_CH4 uses DMA1_Channel7 */
    hdma_tim2_ch4.Instance = DMA1_Channel7;
    hdma_tim2_ch4.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma_tim2_ch4.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma_tim2_ch4.Init.MemInc = DMA_MINC_ENABLE;
    hdma_tim2_ch4.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_tim2_ch4.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    hdma_tim2_ch4.Init.Mode = DMA_CIRCULAR;
    hdma_tim2_ch4.Init.Priority = DMA_PRIORITY_HIGH;

    if (HAL_DMA_Init(&hdma_tim2_ch4) != HAL_OK) {
      Error_Handler();
    }

    /* Link DMA to timer */
    __HAL_LINKDMA(htim_ic, hdma[TIM_DMA_ID_CC4], hdma_tim2_ch4);
  }
}

/**
 * @brief TIM1 initialization for input capture (CC1)
 */
static void MX_TIM1_Init(void) {
  TIM_IC_InitTypeDef sConfigIC = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  htim1.Instance = TIM1;
  htim1.Init.Prescaler = RX_CLOCK_DIV;
  htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim1.Init.Period = 0xFF;
  htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim1.Init.RepetitionCounter = 0;
  htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;

  if (HAL_TIM_IC_Init(&htim1) != HAL_OK)
    Error_Handler();

  /* CH1: Input capture on both edges (CC1 real edge capture) */
  sConfigIC.ICPolarity = TIM_INPUTCHANNELPOLARITY_BOTHEDGE;
  sConfigIC.ICSelection = TIM_ICSELECTION_DIRECTTI;
  sConfigIC.ICPrescaler = TIM_ICPSC_DIV1;
  sConfigIC.ICFilter = 0x0;
  if (HAL_TIM_IC_ConfigChannel(&htim1, &sConfigIC, TIM_CHANNEL_1) != HAL_OK)
    Error_Handler();

  /* CH2: Output compare at 0xFF — overflow DMA sentinel              */
  /* Fires TIM1_CC2 DMA request → same Ch6 → reads CCR1 (stale)      */
  /* TIM_OCMODE_TIMING: no pin output, just generates compare event   */
  sConfigOC.OCMode = TIM_OCMODE_TIMING;
  sConfigOC.Pulse = 0xFF; /* Compare value = timer period      */
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_OC_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
    Error_Handler();
}
/**
 * @brief TIM2 initialization for input capture (CC2)
 */
static void MX_TIM2_Init(void) {
  TIM_IC_InitTypeDef sConfigIC = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  htim2.Instance = TIM2;
  htim2.Init.Prescaler = RX_CLOCK_DIV; // 19 for 2.4 MHz
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 0xFF; // 8-bit counter
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;

  if (HAL_TIM_IC_Init(&htim2) != HAL_OK) {
    Error_Handler();
  }

  /* Input capture configuration for CC2 */
  /* Both edges required for BMC decoding */
  sConfigIC.ICPolarity = TIM_INPUTCHANNELPOLARITY_BOTHEDGE;
  sConfigIC.ICSelection = TIM_ICSELECTION_DIRECTTI;
  sConfigIC.ICPrescaler = TIM_ICPSC_DIV1;
  sConfigIC.ICFilter = 0x0;

  if (HAL_TIM_IC_ConfigChannel(&htim2, &sConfigIC, TIM_CHANNEL_4) != HAL_OK) {
    Error_Handler();
  }

  /* CH4: Output compare at 0xFF — overflow DMA sentinel              */
  /* Fires TIM2_CC2 DMA request → same Ch6 → reads CCR1 (stale)      */
  /* TIM_OCMODE_TIMING: no pin output, just generates compare event   */
  sConfigOC.OCMode = TIM_OCMODE_TIMING;
  sConfigOC.Pulse = 0xFF; /* Compare value = timer period      */
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_OC_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_4) != HAL_OK)
    Error_Handler();
}

/**
 * @brief Comparator 1 initialization (CC1)
 */
static void MX_COMP1_Init(void) {
  __HAL_RCC_SYSCFG_CLK_ENABLE();

  hcomp1.Instance = COMP1;
  hcomp1.Init.InvertingInput = COMP_INVERTINGINPUT_1_2VREFINT;
  hcomp1.Init.NonInvertingInput = COMP_NONINVERTINGINPUT_IO1; // PA1
  hcomp1.Init.Output = COMP_OUTPUT_TIM1IC1;
  hcomp1.Init.OutputPol = COMP_OUTPUTPOL_NONINVERTED;
  hcomp1.Init.Hysteresis = COMP_HYSTERESIS_HIGH;
  hcomp1.Init.Mode = COMP_MODE_HIGHSPEED;
  hcomp1.Init.WindowMode = COMP_WINDOWMODE_DISABLE;
  hcomp1.Init.TriggerMode = COMP_TRIGGERMODE_NONE;

  if (HAL_COMP_Init(&hcomp1) != HAL_OK) {
    Error_Handler();
  }

  if (HAL_COMP_Start(&hcomp1) != HAL_OK) {
    Error_Handler();
  }
}

/**
 * @brief Comparator 2 initialization (CC2)
 */
static void MX_COMP2_Init(void) {
  hcomp2.Instance = COMP2;
  hcomp2.Init.InvertingInput = COMP_INVERTINGINPUT_1_2VREFINT;
  hcomp2.Init.NonInvertingInput = COMP_NONINVERTINGINPUT_IO1; // PA3
  hcomp2.Init.Output = COMP_OUTPUT_TIM2IC4;
  hcomp2.Init.OutputPol = COMP_OUTPUTPOL_NONINVERTED;
  hcomp2.Init.Hysteresis = COMP_HYSTERESIS_HIGH;
  hcomp2.Init.Mode = COMP_MODE_HIGHSPEED;
  hcomp2.Init.WindowMode = COMP_WINDOWMODE_DISABLE;
  hcomp2.Init.TriggerMode = COMP_TRIGGERMODE_NONE;

  if (HAL_COMP_Init(&hcomp2) != HAL_OK) {
    Error_Handler();
  }

  if (HAL_COMP_Start(&hcomp2) != HAL_OK) {
    Error_Handler();
  }
}

/**
 * @brief System Clock Configuration
 */
void SystemClock_Config(void) {
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
  RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL12;
  RCC_OscInitStruct.PLL.PREDIV = RCC_PREDIV_DIV2;

  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType =
      RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_1) != HAL_OK) {
    Error_Handler();
  }

  PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_USB;
  PeriphClkInit.UsbClockSelection = RCC_USBCLKSOURCE_HSI48;

  if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK) {
    Error_Handler();
  }
}

// Call this before USB_Device_Init()

/**
 * @brief  This function is executed in case of error occurrence.
 */
void Error_Handler(void) {
  __disable_irq();
  while (1) {
    /* Error - halt execution */
  }
}

/**
 * @brief DMA interrupt handler for Channel 4-7
 * Channel 6: TIM1 CH1 (CC1) after remapping
 * Channel 7: TIM2 CH4 (CC2)
 */
void DMA1_Channel4_5_6_7_IRQHandler(void) {
  HAL_DMA_IRQHandler(&hdma_tim1_ch1); /* Ch6: TIM1 CC1+CC2 sentinel */
  HAL_DMA_IRQHandler(&hdma_tim2_ch4); /* Ch7: TIM2 CC4+CC2 sentinel */
}
